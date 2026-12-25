"""A probe, never merged: the same-page arm of the translations timing test, with retail Firefox 159, the published firefox-78 and the firefox-79 candidate alternated in one job.

Rule, written before any number: per job, the middle mean of the per-round differences ff79 - ff78 (same round) of domContentLoadedEventEnd and of loadEventEnd, both from
responseEnd. Over the jobs: mean and 95% interval (Student t). firefox-79 is a regression if the whole interval is above zero for either reading.

Second run, the piece: ff79bis is ff79 again (the A/A control: ff79bis - ff79 must sit on zero) and ff79s is ff79 without the two statements of FrameTree.js that build the
closed-shadow-root helpers in the isolated world. ff79 - ff79s is the cost of the piece, ff79s - ff78 what remains. All four of our engines get the same rewrite of omni.ja
(Juggler's cached bytecode dropped), only ff79s changes code. The order the browsers start and load in follows a Williams design over the job and the round.
"""
import hashlib
import importlib
import json
import os
import pathlib
import re
import shutil
import statistics
import struct
import subprocess
import sys
import time
import zipfile
import zlib
from datetime import datetime
from importlib.metadata import version

TEST = "test_a_long_page_reads_the_same_with_translations_off_as_on_retail_e2e"
ARMS = ("retail", "ff78", "ff79", "ff79bis", "ff79s")
OURS = ARMS[1:]
SEQS = [[ARMS[(x + i) % 5] for x in base] for base in ((0, 1, 4, 2, 3), (3, 2, 4, 1, 0)) for i in range(5)]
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


def rewrite(binary, cut):
    ff, done = pathlib.Path(binary).parent, []
    for jar in [ff / "omni.ja", ff / "browser" / "omni.ja"]:
        entries = read_jar(jar)
        scripts = [e for e in entries if "juggler" in e and e.rsplit("/", 1)[-1] == "FrameTree.js"]
        if not scripts:
            continue
        for entry in scripts:
            text = entries[entry].decode("utf-8")
            done.append({"sha256": hashlib.sha256(entries[entry]).hexdigest(), "helpers": "CLOSED_SHADOW_ROOTS_SOURCE" in text, "cut": 0})
            if cut:
                text, done[-1]["cut"] = CUT.subn("", text)
                entries[entry] = text.encode("utf-8")
        with zipfile.ZipFile(jar, "w", zipfile.ZIP_STORED) as out:
            for entry, body in entries.items():
                if not (entry.startswith("jsloader/") and "juggler" in entry):
                    out.writestr(entry, body)
    assert len(done) == 1 and done[0]["cut"] == int(cut), done
    return done[0]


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
    for arm in ("ff78", "ff79"):
        binaries[arm], meta[arm] = unpack("asset-" + arm, "arm-" + arm)
    assert meta["ff78"]["package_sha256"] == PUB78, meta["ff78"]
    for arm in ("ff79bis", "ff79s"):
        shutil.copytree("arm-ff79", "arm-" + arm)
        binaries[arm] = str((pathlib.Path("arm-" + arm) / pathlib.Path(binaries["ff79"]).relative_to(pathlib.Path("arm-ff79").resolve())).resolve())
        meta[arm] = dict(meta["ff79"])
    for arm in OURS:
        meta[arm]["frametree"] = rewrite(binaries[arm], arm == "ff79s")
        print("frametree", arm, meta[arm]["frametree"], flush=True)
    assert meta["ff79"]["frametree"]["helpers"] and not meta["ff78"]["frametree"]["helpers"]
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
    stop = datetime.fromisoformat(os.environ["STOP_AT"]).timestamp() if os.environ.get("STOP_AT") else None
    for round_ in range(int(os.environ.get("ROUNDS", "36"))):
        if stop and round_ and time.time() > stop:
            break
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
              for a, b in (("ff79", "ff78"), ("ff79bis", "ff79"), ("ff79", "ff79s"), ("ff79s", "ff78"))), flush=True)
    pathlib.Path("bench-%d.json" % job).write_text(json.dumps({"job": job, "meta": meta, "ready": ready, "loads": loads, "cpu": os.environ.get("PROCESSOR_IDENTIFIER")}))


if __name__ == "__main__":
    if sys.argv[1] == "worker":
        worker(sys.argv[2], sys.argv[3])
    else:
        main(int(sys.argv[1]))
