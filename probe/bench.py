"""A probe, never merged: the same-page arm of the translations timing test, with retail Firefox 159, the published firefox-78 and the final firefox-79 candidate
(D9, taken from its release-files) alternated in one job. All engines run as shipped: omni.ja is read, never rewritten.

Rule, written before any number: per job, the middle mean of the per-round differences (same round) of domContentLoadedEventEnd and of loadEventEnd, both from
responseEnd. Over the jobs: mean and 95% interval (Student t). d9bis is a copy of d9 (the A/A control): d9bis - d9 must contain zero, or the bench does not count.
d9 - ff78 is the answer. The order the browsers start and load in follows a Williams design over the job and the round.
"""
import hashlib
import importlib
import json
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib
from importlib.metadata import version

TEST = "test_a_long_page_reads_the_same_with_translations_off_as_on_retail_e2e"
ARMS = ("retail", "ff78", "d9", "d9bis")
OURS = ARMS[1:]
SEQS = [[ARMS[(x + i) % 4] for x in (0, 1, 3, 2)] for i in range(4)]
CUT = re.compile(r"Cu\.evalInSandbox\(CLOSED_SHADOW_ROOTS_SOURCE, sandbox\)\(Cu\.exportFunction\(closedShadowRootOf, sandbox\),?\s*(?:Cu\.exportFunction\(closedShadowRootsOf, sandbox\))?\);")
# The sha256 the firefox-78 release publishes for its Windows package.
PUB78 = "6cdb6b183928fd4bba4a2a57156bca80df29c19c2521047561b367bfd2ea6951"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def unpack(folder, to):
    archives = [p for p in pathlib.Path(folder).rglob("*.zip")]
    assert len(archives) == 1, archives
    zipfile.ZipFile(archives[0]).extractall(to)
    found = sorted(pathlib.Path(to).rglob("firefox.exe"), key=lambda p: len(p.parts))[0].resolve()
    ini = dict(line.split("=", 1) for line in (found.parent / "application.ini").read_text().splitlines() if "=" in line)
    meta = {"package_sha256": sha256(archives[0]), "build_id": ini["BuildID"], "xul_sha256": sha256(found.parent / "xul.dll")}
    return str(found), meta


def read_jar(jar):
    """Entries of Mozilla's optimized jar: the central directory comes first, so zipfile refuses it."""
    data = jar.read_bytes()
    end = data.rfind(b"PK\x05\x06")
    count, _, at = struct.unpack_from("<HII", data, end + 10)
    entries = {}
    for _ in range(count):
        method, = struct.unpack_from("<H", data, at + 10)
        size, = struct.unpack_from("<I", data, at + 20)
        n, extra, comment = struct.unpack_from("<HHH", data, at + 28)
        local, = struct.unpack_from("<I", data, at + 42)
        name = data[at + 46:at + 46 + n].decode("utf-8")
        ln, le = struct.unpack_from("<HH", data, local + 26)
        body = data[local + 30 + ln + le:local + 30 + ln + le + size]
        entries[name] = zlib.decompress(body, -15) if method == 8 else body
        at += 46 + n + extra + comment
    return entries


def frametree(binary):
    """What the shipped omni.ja holds: the FrameTree.js of Juggler, and whether it still builds the closed-shadow-root helpers as it creates the world."""
    ff, done = pathlib.Path(binary).parent, []
    for jar in [ff / "omni.ja", ff / "browser" / "omni.ja"]:
        for entry, body in read_jar(jar).items():
            if "juggler" in entry and entry.rsplit("/", 1)[-1] == "FrameTree.js":
                text = body.decode("utf-8")
                done.append({"entry": entry, "sha256": hashlib.sha256(body).hexdigest(), "helpers": "CLOSED_SHADOW_ROOTS_SOURCE" in text, "eager": bool(CUT.search(text))})
    return done


def serve(load, ready):
    print("@" + json.dumps(ready), flush=True)
    for line in sys.stdin:
        if line.strip() != "load":
            break
        print("@" + json.dumps(load()["times"]), flush=True)


def worker(arm, binary):
    sys.path.insert(0, os.environ["TESTS"])
    t = importlib.import_module(TEST)
    ready = {"page": hashlib.sha256(t.PAGE.encode()).hexdigest(), "core": version("invisible-core"), "wrapper": version("invisible-playwright")}
    with t._Site() as site:
        if arm == "retail":
            session = t.RetailSession(t.retail_executable(), t.CASES[t.CASE][0], prefs=t.RETAIL_FOCUS_PREFS)
            session.__enter__()
            try:
                driver = t.RetailDriver(session)
                ready["translations"] = driver.chrome.script(t.PREF_JS)["value"]
                serve(lambda: t._load(site, driver, True, False), ready)
            finally:
                session.__exit__(None, None, None)
        else:
            with t.launch_case(binary, t.CASE, extra_args=t.MARIONETTE_ARGS, extra_prefs={"marionette.port": 0}) as browser:
                page = browser.new_context().new_page()
                chrome = t.Chrome(page)
                try:
                    driver = t.PlaywrightDriver(page, chrome)
                    ready["translations"] = chrome.script(t.PREF_JS)["value"]
                    serve(lambda: t._load(site, driver, True, False), ready)
                finally:
                    chrome.close()


def middle_mean(values):
    ordered = sorted(values)
    cut = len(ordered) // 4
    middle = ordered[cut:len(ordered) - cut]
    return sum(middle) / len(middle)


def answer(name, proc):
    for line in proc.stdout:
        if line.startswith("@"):
            return json.loads(line[1:])
        print(name, line.rstrip()[:300], flush=True)
    raise SystemExit("%s ended with %s" % (name, proc.wait()))


def main(job):
    binaries, meta = {"retail": "-"}, {}
    for arm in ("ff78", "d9"):
        binaries[arm], meta[arm] = unpack("asset-" + arm, "arm-" + arm)
    assert meta["ff78"]["package_sha256"] == PUB78, meta["ff78"]
    shutil.copytree("arm-d9", "arm-d9bis")
    binaries["d9bis"] = str((pathlib.Path("arm-d9bis") / pathlib.Path(binaries["d9"]).relative_to(pathlib.Path("arm-d9").resolve())).resolve())
    meta["d9bis"] = dict(meta["d9"])
    for arm in OURS:
        meta[arm]["frametree"] = frametree(binaries[arm])
        print("meta", arm, meta[arm], flush=True)
    py = {arm: os.environ["PY_78" if arm == "ff78" else "PY_79"] for arm in ARMS}
    tests = {arm: os.environ["TESTS_78" if arm == "ff78" else "TESTS_79"] for arm in ARMS}
    seals = {arm: os.path.abspath("seal-%s.json" % arm) for arm in OURS}     # each engine with a seal of its own build, made by the core of its arm
    sealing = [subprocess.Popen([py[arm], "-m", "invisible_core", "seal", "--binary", binaries[arm], "-o", seals[arm]]) for arm in OURS]
    assert [p.wait() for p in sealing] == [0] * len(OURS)
    procs, ready = {}, {}
    for arm in SEQS[job % len(SEQS)]:
        env = {**os.environ, "TESTS": tests[arm], "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1"}
        if arm in seals:
            env["INVISIBLE_SEAL_FILE"] = seals[arm]
        procs[arm] = subprocess.Popen([py[arm], "-u", __file__, "worker", arm, binaries[arm]], env=env, stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, text=True, encoding="utf-8", errors="replace")
        ready[arm] = answer(arm, procs[arm])
        print("ready", arm, ready[arm], flush=True)
    assert len({r["page"] for r in ready.values()}) == 1 and ready["retail"]["translations"] is True and all(ready[a]["translations"] is False for a in OURS), ready
    loads = {arm: [] for arm in ARMS}
    for round_ in range(int(os.environ["ROUNDS"])):
        for arm in SEQS[(round_ + job) % len(SEQS)]:
            procs[arm].stdin.write("load\n")
            procs[arm].stdin.flush()
            loads[arm].append(answer(arm, procs[arm]))
    for proc in procs.values():
        proc.stdin.write("quit\n")
        proc.stdin.flush()
        proc.wait(timeout=60)
    for key in ("dom_content_loaded", "load"):
        v = {arm: [load[key] for load in loads[arm]] for arm in ARMS}
        print("SUMMARY job=%d %s n=%d" % (job, key, len(v["retail"])), " ".join("%s-%s=%.3f" % (a, b, middle_mean([x - y for x, y in zip(v[a], v[b])]))
              for a, b in (("d9", "ff78"), ("d9bis", "d9"))), flush=True)
    pathlib.Path("bench-%d.json" % job).write_text(json.dumps({"job": job, "meta": meta, "ready": ready, "loads": loads, "cpu": os.environ.get("PROCESSOR_IDENTIFIER")}))


if __name__ == "__main__":
    if sys.argv[1] == "worker":
        worker(sys.argv[2], sys.argv[3])
    else:
        main(int(sys.argv[1]))
