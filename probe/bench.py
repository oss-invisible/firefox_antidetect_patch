"""A probe, never merged: the same-page arm of the translations timing test, with retail Firefox 159, the published firefox-78 and the firefox-79 candidate alternated in one job.

Rule, written before any number: per job, the middle mean of the per-round differences ff79 - ff78 (same round) of domContentLoadedEventEnd and of loadEventEnd, both from
responseEnd. Over the jobs: mean and 95% interval (Student t). firefox-79 is a regression if the whole interval is above zero for either reading.
"""
import hashlib
import importlib
import itertools
import json
import os
import pathlib
import statistics
import subprocess
import sys
import zipfile
from importlib.metadata import version

TEST = "test_a_long_page_reads_the_same_with_translations_off_as_on_retail_e2e"
ARMS = ("retail", "ff78", "ff79")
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
    py = {"retail": os.environ["PY_79"], "ff78": os.environ["PY_78"], "ff79": os.environ["PY_79"]}
    tests = {"retail": os.environ["TESTS_79"], "ff78": os.environ["TESTS_78"], "ff79": os.environ["TESTS_79"]}
    seals = {}
    for arm in ("ff78", "ff79"):     # each engine with a seal of its own build, made by the core of its arm
        seals[arm] = os.path.abspath("seal-%s.json" % arm)
        subprocess.run([py[arm], "-m", "invisible_core", "seal", "--binary", binaries[arm], "-o", seals[arm]], check=True)
    procs, ready = {}, {}
    for arm in ARMS:
        env = {**os.environ, "TESTS": tests[arm], "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1"}
        if arm in seals:
            env["INVISIBLE_SEAL_FILE"] = seals[arm]
        procs[arm] = subprocess.Popen([py[arm], "-u", __file__, "worker", arm, binaries[arm]], env=env, stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, text=True, encoding="utf-8", errors="replace")
        ready[arm] = answer(arm, procs[arm])
        print("ready", arm, ready[arm], flush=True)
    assert len({r["page"] for r in ready.values()}) == 1 and ready["retail"]["translations"] is True and ready["ff78"]["translations"] is ready["ff79"]["translations"] is False, ready
    loads = {arm: [] for arm in ARMS}
    orders = list(itertools.permutations(ARMS))
    for round_ in range(int(os.environ.get("ROUNDS", "36"))):
        for arm in orders[(round_ + job) % len(orders)]:
            procs[arm].stdin.write("load\n")
            procs[arm].stdin.flush()
            loads[arm].append(answer(arm, procs[arm]))
    for proc in procs.values():
        proc.stdin.write("quit\n")
        proc.stdin.flush()
        proc.wait(timeout=60)
    for key in ("dom_content_loaded", "load"):
        v = {arm: [load[key] for load in loads[arm]] for arm in ARMS}
        print("SUMMARY job=%d %s d78=%.3f d79=%.3f 79-78=%.3f retail_median=%.1f" % (
            job, key,
            middle_mean([a - b for a, b in zip(v["ff78"], v["retail"])]),
            middle_mean([a - b for a, b in zip(v["ff79"], v["retail"])]),
            middle_mean([a - b for a, b in zip(v["ff79"], v["ff78"])]),
            statistics.median(v["retail"])), flush=True)
    pathlib.Path("bench-%d.json" % job).write_text(json.dumps({"job": job, "meta": meta, "ready": ready, "loads": loads, "cpu": os.environ.get("PROCESSOR_IDENTIFIER")}))


if __name__ == "__main__":
    if sys.argv[1] == "worker":
        worker(sys.argv[2], sys.argv[3])
    else:
        main(int(sys.argv[1]))
