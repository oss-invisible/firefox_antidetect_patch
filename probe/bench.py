"""A probe, never merged: is D9 - firefox-78 on the same-page load the frame clock? The published firefox-78 and the final firefox-79 candidate (D9), each as it ships and
with layout.frame_rate = -1 (the hardware vsync source: no software vsync, no grid), alternated in one job. The load is the test's own, with its waits.

Rule, written before any number: per job, the middle mean of the per-round differences (same round) from responseEnd; over the jobs, mean and 95% interval (Student t).
On domContentLoadedEventEnd: the cause is the clock if the interval of (d9 - ff78) - (d9fr - ff78fr) is wholly above zero; it is not the clock if the interval of
d9fr - ff78fr is wholly above zero; if neither, not decided with these machines.

Aside, and in no rule: the first contentful paint of every load (read after it), and in a few loads after the measurement, with a requestAnimationFrame chain in the
page, how many of its callbacks run between responseEnd and DOMContentLoaded, on the two arms as they ship.
"""
import hashlib
import importlib
import json
import os
import pathlib
import subprocess
import sys
import threading
import time
import zipfile
from datetime import datetime
from importlib.metadata import version

TEST = "test_a_long_page_reads_the_same_with_translations_off_as_on_retail_e2e"
ARMS = ("ff78", "d9", "ff78fr", "d9fr")
CLIENT = {"ff78": "78", "d9": "79", "ff78fr": "78", "d9fr": "79"}
SEQS = [[ARMS[(x + i) % 4] for x in (0, 1, 3, 2)] for i in range(4)]
# The sha256 the firefox-78 release publishes for its Windows package, and that of the package of the final candidate (in its checksums.txt).
PUB78 = "6cdb6b183928fd4bba4a2a57156bca80df29c19c2521047561b367bfd2ea6951"
D9 = "9d25e5eb781f"
PAINT_JS = """(() => { const r = %s; const n = performance.getEntriesByType('navigation')[0];
  const p = performance.getEntriesByName('first-contentful-paint')[0]; r.times.fcp = p ? p.startTime - n.responseEnd : null; return r; })()"""
CHAIN_JS = """(() => { window.__raf = []; const tick = () => { window.__raf.push(performance.now()); if (window.__raf.length < 200) requestAnimationFrame(tick); };
  requestAnimationFrame(tick); })();"""
CHAIN_READ = """() => { const n = performance.getEntriesByType('navigation')[0];
  return {raf: window.__raf.filter(t => t >= n.responseEnd && t <= n.domContentLoadedEventStart).length, dcl: n.domContentLoadedEventEnd - n.responseEnd}; }"""
PREF_RATE = "return JSON.stringify({value: Services.prefs.getIntPref('layout.frame_rate')});"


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


def serve(steps, ready):
    print("@" + json.dumps(ready), flush=True)
    for line in sys.stdin:
        step = steps.get(line.strip())
        if step is None:
            break
        print("@" + json.dumps(step()), flush=True)


def worker(binary):
    sys.path.insert(0, os.environ["TESTS"])
    t = importlib.import_module(TEST)
    ready = {"page": hashlib.sha256(t.PAGE.encode()).hexdigest(), "core": version("invisible-core"), "wrapper": version("invisible-playwright")}
    t.READ_JS = PAINT_JS % t.READ_JS
    prefs = {"marionette.port": 0, **json.loads(os.environ.get("EXTRA_PREFS") or "{}")}
    with t._Site() as site, t.launch_case(binary, t.CASE, extra_args=t.MARIONETTE_ARGS, extra_prefs=prefs) as browser:
        page = browser.new_context().new_page()
        chrome = t.Chrome(page)
        try:
            driver = t.PlaywrightDriver(page, chrome)
            ready["translations"] = chrome.script(t.PREF_JS)["value"]
            ready["frame_rate_at_launch"] = chrome.script(PREF_RATE)["value"]
            if os.environ.get("HARDWARE_VSYNC") and ready["frame_rate_at_launch"] != -1:
                chrome.script("Services.prefs.setIntPref('layout.frame_rate', -1); return JSON.stringify({value: 1});")
            ready["frame_rate"] = chrome.script(PREF_RATE)["value"]

            def load():
                return t._load(site, driver, True, False)["times"]

            def count():
                with t._new_window(driver) as tab:
                    tab.page.add_init_script(CHAIN_JS)
                    tab.goto(site.url("/page"))
                    t.wait_until(lambda: tab.eval("window.probe.snapshots.length >= 2"), t.DEADLINE_S, lambda: tab.wait_for_timeout(100))
                    tab.goto(site.url("/page"))
                    return tab.page.evaluate(CHAIN_READ)

            serve({"load": load, "count": count}, ready)
        finally:
            chrome.close()


def middle_mean(values):
    ordered = sorted(values)
    cut = len(ordered) // 4
    middle = ordered[cut:len(ordered) - cut]
    return sum(middle) / len(middle)


def kill(proc):
    subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)


def answer(name, proc):
    """The next "@" line of a worker, or None if it ended or said nothing for two minutes."""
    watchdog = threading.Timer(120, kill, (proc,))
    watchdog.start()
    try:
        for line in proc.stdout:
            if line.startswith("@"):
                return json.loads(line[1:])
            print(name, line.rstrip()[:300], flush=True)
        print(name, "ended with", proc.wait(), flush=True)
        return None
    finally:
        watchdog.cancel()


def ask(name, proc, step="load"):
    try:
        proc.stdin.write(step + "\n")
        proc.stdin.flush()
    except OSError:
        return None
    return answer(name, proc)


def main(job):
    binaries, meta = {}, {}
    for arm in ("ff78", "d9"):
        binaries[arm], meta[arm] = unpack("asset-" + arm, "arm-" + arm)
        binaries[arm + "fr"], meta[arm + "fr"] = binaries[arm], meta[arm]
    assert meta["ff78"]["package_sha256"] == PUB78 and meta["d9"]["package_sha256"].startswith(D9), meta
    py = {c: os.environ["PY_" + c] for c in ("78", "79")}
    tests = {c: os.environ["TESTS_" + c] for c in ("78", "79")}
    wanted = [(arm, CLIENT[arm]) for arm in ARMS]
    seals = {key: os.path.abspath("seal-%s-%s.json" % key) for key in wanted}     # each engine with a seal of its own build, made by the core of its arm
    sealing = {key: subprocess.Popen([py[key[1]], "-m", "invisible_core", "seal", "--binary", binaries[key[0]], "-o", seals[key]]) for key in wanted}
    sealed = {key: p.wait() == 0 for key, p in sealing.items()}
    print("sealed", {"%s/%s" % k: v for k, v in sealed.items()}, flush=True)

    def start(arm, client, extra):
        env = {**os.environ, "TESTS": tests[client], "INVISIBLE_SEAL_FILE": seals[(arm, client)], "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1", **extra}
        proc = subprocess.Popen([py[client], "-u", __file__, "worker", binaries[arm]], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                text=True, encoding="utf-8", errors="replace")
        ready = answer(arm, proc)
        if ready is None or ask(arm, proc) is None:     # one load, not counted
            kill(proc)
            return None
        return proc, {**ready, "client": client}

    procs, ready = {}, {}
    for arm in SEQS[job % 4]:
        extra = {"HARDWARE_VSYNC": "1", "EXTRA_PREFS": json.dumps({"layout.frame_rate": -1})} if arm.endswith("fr") else {}
        for attempt in (extra, {"HARDWARE_VSYNC": "1"} if extra else {}):
            got = start(arm, CLIENT[arm], attempt)
            if got:
                procs[arm], ready[arm] = got
                print("ready", arm, ready[arm], flush=True)
                break
            print("NOT STARTED", arm, attempt, flush=True)
    assert sorted(procs) == sorted(ARMS), sorted(procs)
    assert len({r["page"] for r in ready.values()}) == 1 and all(r["translations"] is False for r in ready.values()), ready
    loads = {arm: [] for arm in ARMS}
    stop = min(time.time() + float(os.environ["SECONDS_MEASURE"]), datetime.fromisoformat(os.environ["STOP_AT"]).timestamp())
    took = 0.0
    for round_ in range(1000):
        if round_ and time.time() + took > stop:
            break
        began = time.time()
        for arm in SEQS[(round_ + job) % 4]:
            if arm not in procs:
                continue
            got = ask(arm, procs[arm])
            if got is None:     # an arm that dies keeps the rounds it did, which still pair by their index
                kill(procs.pop(arm))
                print("DEAD", arm, "at round", round_, flush=True)
                continue
            loads[arm].append(got)
        took = time.time() - began

    def write(counts):
        pathlib.Path("bench-%d.json" % job).write_text(json.dumps({"job": job, "meta": meta, "ready": ready, "loads": loads, "counts": counts,
                                                                  "cpu": os.environ.get("PROCESSOR_IDENTIFIER")}))

    counts = {"ff78": [], "d9": []}
    write(counts)
    end = datetime.fromisoformat(os.environ["SIDE_STOP_AT"]).timestamp()
    for number in range(7):
        for arm in ("ff78", "d9") if (number + job) % 2 else ("d9", "ff78"):
            if arm in procs and time.time() < end:
                got = ask(arm, procs[arm], "count")
                if got is None:
                    kill(procs.pop(arm))
                else:
                    counts[arm].append(got)
    write(counts)
    for proc in procs.values():
        proc.stdin.write("quit\n")
        proc.stdin.flush()
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            kill(proc)
    for key in ("dom_content_loaded", "load"):
        print("SUMMARY job=%d %s" % (job, key), " ".join("%s-%s=%.3f(n=%d)" % (a, b, middle_mean([x[key] - y[key] for x, y in zip(loads[a], loads[b])]), min(len(loads[a]), len(loads[b])))
                                                  for a, b in (("d9", "ff78"), ("d9fr", "ff78fr"))), flush=True)


if __name__ == "__main__":
    if sys.argv[1] == "worker":
        worker(sys.argv[2])
    else:
        main(int(sys.argv[1]))
