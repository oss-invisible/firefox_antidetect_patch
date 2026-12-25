"""A probe, never merged: the same-page arm of the translations timing test, the published firefox-78 and the final firefox-79 candidate (D9) alternated in one job, to find
which part of D9 - firefox-78 is Juggler, the client (core and wrapper) or the frame clock.

Arms: ff78; d9; d9rw (d9, its own Juggler written back into omni.ja); d9jug (d9 with the Juggler of firefox-78); d9cli78 (d9 with core and wrapper of the 78 line);
ff78fr and d9fr (layout.frame_rate = -1: the hardware vsync source, so no software vsync and no grid). The measured navigation is the second goto of the page, as in the
test; the only change is that the load ends at its loadEventEnd, without the two seconds the test waits after it.

Rule, written before any number: per job, the middle mean of the per-round differences (same round) of domContentLoadedEventEnd and of loadEventEnd, both from
responseEnd. Over the jobs: mean and 95% interval (Student t). d9rw - d9 must contain zero, or the bench does not count. d9rw - d9jug is Juggler; d9 - d9cli78 is the
client; the frame clock is the cause if d9fr - ff78fr contains zero and (d9 - ff78) - (d9fr - ff78fr) does not. The order the browsers start and load in follows a
Williams design over the job and the round.
"""
import hashlib
import importlib
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import threading
import zipfile
import zlib
from datetime import datetime
from importlib.metadata import version

TEST = "test_a_long_page_reads_the_same_with_translations_off_as_on_retail_e2e"
ARMS = ("ff78", "d9", "d9rw", "d9jug", "d9cli78", "ff78fr", "d9fr")
CLIENT = {"ff78": "78", "d9": "79", "d9rw": "79", "d9jug": "79", "d9cli78": "78", "ff78fr": "78", "d9fr": "79"}
SEQS = [[ARMS[(x + i) % 7] for x in base] for base in ((0, 1, 6, 2, 5, 3, 4), (4, 3, 5, 2, 6, 1, 0)) for i in range(7)]
# The sha256 the firefox-78 release publishes for its Windows package, and that of the package of the final candidate (in its checksums.txt).
PUB78 = "6cdb6b183928fd4bba4a2a57156bca80df29c19c2521047561b367bfd2ea6951"
D9 = "9d25e5eb781f"
RAF_JS = """() => new Promise(done => { const at = []; const tick = t => { at.push(t); if (at.length < 61) requestAnimationFrame(tick);
  else done(at.slice(1).map((v, i) => v - at[i]).sort((x, y) => x - y)[30]); }; requestAnimationFrame(tick); })"""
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


def swap_juggler(binary, source):
    """The Juggler entries of omni.ja replaced with those of another build; Juggler's cached bytecode is dropped, so the sources are what runs."""
    to, of, done = pathlib.Path(binary).parent, pathlib.Path(source).parent, []
    for name in ("omni.ja", "browser/omni.ja"):
        mine, theirs = read_jar(to / name), read_jar(of / name)
        if not any("juggler" in e for e in mine):
            continue
        old = {e: v for e, v in mine.items() if "juggler" in e and not e.startswith("jsloader/")}
        new = {e: v for e, v in theirs.items() if "juggler" in e and not e.startswith("jsloader/")}
        out = {e: v for e, v in mine.items() if "juggler" not in e}
        out.update(new)
        with zipfile.ZipFile(to / name, "w", zipfile.ZIP_STORED) as jar:
            for entry, data in out.items():
                jar.writestr(entry, data)
        done.append({"jar": name, "files": len(old), "new_files": len(new), "gone": sorted(set(old) - set(new)), "added": sorted(set(new) - set(old)),
                     "changed": sorted(e.rsplit("/", 1)[-1] for e in set(old) & set(new) if old[e] != new[e])})
    assert done, binary
    return done


def serve(load, ready):
    print("@" + json.dumps(ready), flush=True)
    for line in sys.stdin:
        if line.strip() != "load":
            break
        print("@" + json.dumps(load()["times"]), flush=True)


def worker(binary):
    sys.path.insert(0, os.environ["TESTS"])
    t = importlib.import_module(TEST)
    ready = {"page": hashlib.sha256(t.PAGE.encode()).hexdigest(), "core": version("invisible-core"), "wrapper": version("invisible-playwright")}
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
            ready["raf_ms"] = page.evaluate(RAF_JS)

            def load():
                # t._load(site, driver, True, False) up to the loadEventEnd of the second goto.
                with t._new_window(driver) as tab:
                    tab.goto(site.url("/page"))
                    t.wait_until(lambda: tab.eval("window.probe.snapshots.length >= 2"), t.DEADLINE_S, lambda: tab.wait_for_timeout(100))
                    tab.goto(site.url("/page"))
                    t.wait_until(lambda: tab.eval("performance.getEntriesByType('navigation')[0].loadEventEnd > 0"), t.DEADLINE_S, lambda: tab.wait_for_timeout(100))
                    return tab.eval(t.READ_JS)

            serve(load, ready)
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


def ask(name, proc):
    try:
        proc.stdin.write("load\n")
        proc.stdin.flush()
    except OSError:
        return None
    return answer(name, proc)


def main(job):
    binaries, meta = {}, {}
    for arm in ("ff78", "d9"):
        binaries[arm], meta[arm] = unpack("asset-" + arm, "arm-" + arm)
    assert meta["ff78"]["package_sha256"] == PUB78 and meta["d9"]["package_sha256"].startswith(D9), meta
    for arm, of in (("d9rw", "d9"), ("d9jug", "d9"), ("d9cli78", "d9"), ("ff78fr", "ff78"), ("d9fr", "d9")):
        shutil.copytree("arm-" + of, "arm-" + arm)
        binaries[arm] = str((pathlib.Path("arm-" + arm) / pathlib.Path(binaries[of]).relative_to(pathlib.Path("arm-" + of).resolve())).resolve())
        meta[arm] = dict(meta[of])
    for arm, of in (("d9rw", "d9"), ("d9jug", "ff78")):
        meta[arm]["juggler"] = swap_juggler(binaries[arm], binaries[of])
        print("juggler", arm, "from", of, meta[arm]["juggler"], flush=True)
    py = {c: os.environ["PY_" + c] for c in ("78", "79")}
    tests = {c: os.environ["TESTS_" + c] for c in ("78", "79")}
    wanted = [(arm, CLIENT[arm]) for arm in ARMS] + [("d9jug", "78")]
    seals = {key: os.path.abspath("seal-%s-%s.json" % key) for key in wanted}     # each engine with a seal of its own build, made by the core of its arm
    sealing = {key: subprocess.Popen([py[key[1]], "-m", "invisible_core", "seal", "--binary", binaries[key[0]], "-o", seals[key]]) for key in wanted}
    sealed = {key: p.wait() == 0 for key, p in sealing.items()}
    print("sealed", {"%s/%s" % k: v for k, v in sealed.items()}, flush=True)

    def start(arm, client, extra):
        env = {**os.environ, "TESTS": tests[client], "INVISIBLE_SEAL_FILE": seals[(arm, client)], "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1", **extra}
        proc = subprocess.Popen([py[client], "-u", __file__, "worker", binaries[arm]], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                text=True, encoding="utf-8", errors="replace")
        ready = answer(arm, proc)
        if ready is None or ask(arm, proc) is None:     # one load, not counted: a Juggler the client cannot drive shows here
            kill(proc)
            return None
        return proc, {**ready, "client": client}

    procs, ready = {}, {}
    for arm in SEQS[job % len(SEQS)]:
        extra = {"HARDWARE_VSYNC": "1", "EXTRA_PREFS": json.dumps({"layout.frame_rate": -1})} if arm.endswith("fr") else {}
        tries = [(CLIENT[arm], extra)]
        if arm == "d9jug":
            tries.append(("78", extra))
        if arm.endswith("fr"):
            tries.append((CLIENT[arm], {"HARDWARE_VSYNC": "1"}))
        for client, env in tries:
            got = start(arm, client, env)
            if got:
                procs[arm], ready[arm] = got
                print("ready", arm, ready[arm], flush=True)
                break
            print("NOT STARTED", arm, "client", client, env, flush=True)
    assert "ff78" in procs and "d9" in procs, sorted(procs)
    assert len({r["page"] for r in ready.values()}) == 1 and all(r["translations"] is False for r in ready.values()), ready
    loads = {arm: [] for arm in ARMS}
    stop = datetime.fromisoformat(os.environ["STOP_AT"]).timestamp()
    for round_ in range(int(os.environ["ROUNDS"])):
        if round_ and datetime.now().timestamp() > stop:
            break
        for arm in SEQS[(round_ + job) % len(SEQS)]:
            if arm not in procs:
                continue
            got = ask(arm, procs[arm])
            if got is None:     # an arm that dies keeps the rounds it did, which still pair by their index
                kill(procs.pop(arm))
                print("DEAD", arm, "at round", round_, flush=True)
                continue
            loads[arm].append(got)
    for proc in procs.values():
        proc.stdin.write("quit\n")
        proc.stdin.flush()
        try:
            proc.wait(timeout=60)
        except subprocess.TimeoutExpired:
            kill(proc)
    pathlib.Path("bench-%d.json" % job).write_text(json.dumps({"job": job, "meta": meta, "ready": ready, "loads": loads, "cpu": os.environ.get("PROCESSOR_IDENTIFIER")}))
    for key in ("dom_content_loaded", "load"):
        v = {arm: [load[key] for load in loads[arm]] for arm in ARMS}
        print("SUMMARY job=%d %s" % (job, key), " ".join("%s-%s=%.3f(n=%d)" % (a, b, middle_mean([x - y for x, y in zip(v[a], v[b])]), min(len(v[a]), len(v[b])))
              for a, b in (("d9", "ff78"), ("d9rw", "d9"), ("d9rw", "d9jug"), ("d9", "d9cli78"), ("d9fr", "ff78fr")) if v[a] and v[b]), flush=True)


if __name__ == "__main__":
    if sys.argv[1] == "worker":
        worker(sys.argv[2])
    else:
        main(int(sys.argv[1]))
