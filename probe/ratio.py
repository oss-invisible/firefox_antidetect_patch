"""Windows: where does the 8-10% on the DOM loops between ours and stock come from: the binary, or what it is started with?

Arms: `stock_retail`, stock Firefox 159 started as the wrapper's e2e start their retail reference (tests/_retail_reference.py, class
RetailSession: Marionette, a profile of its own, first-run prefs, a window on the job's desktop, no Marionette recommended prefs);
`ours_retail`, our candidate binary started by that same class with that same profile (if it starts; no seal, no wrapper);
`ours_wrapper`, ours started by its wrapper with a window; `stock_headless`, stock with -headless as before. Each job tries every arm
with 2 loads (an arm that does not answer is left out), then 8 passes with the arms alternated.

Usage: ratio.py run <job index> <out.json> <name>=<firefox binary> ...   |   ratio.py compare <folder of out.json>

THE RULE, written before any number of this run was read (the verdicts are the same as for runs 51821606547 and 51822830889).
- Readings per load: `fine_none`, `fine_closed`, `fine_open`, `fine_calc` (ns per turn, mean of the middle 21 of 31 rounds; `calc` is
  integer arithmetic with no DOM, same number of turns); `none_calc`, `closed_calc`, `open_calc` (DOM time over pure computation).
- Pairs: loads in the same pass of the same job. Wilcoxon signed-rank two-sided; AUC over single loads; median relative difference.
- DIFFERENT: p < 0.005 AND AUC >= 0.75 or <= 0.25 AND the same sign of the median in every job. SAME: not DIFFERENT and median relative
  difference within 5%. Otherwise UNCLEAR. The machine decides by its median, not by a single load: medians per job are printed.
- Reading: ours_retail SAME as stock_retail and ours_wrapper faster = a pref of ours or our launch does it (the javascript, js, dom,
  browser.tabs.remote, security.sandbox and fission prefs that differ are printed). ours_retail faster than stock_retail = the build
  (PGO, LTO, alignment).
- From outside, during each load: priority class, power throttling, and whether the foreground window is one of the tree.
"""
import collections
import http.server
import json
import math
import os
import pathlib
import queue
import re
import statistics
import subprocess
import sys
import tempfile
import threading
import time

PREFS = {"browser.shell.checkDefaultBrowser": False, "browser.startup.homepage_override.mstone": "ignore",
         "browser.aboutwelcome.enabled": False, "datareporting.policy.dataSubmissionEnabled": False,
         "app.update.disabledForTesting": True, "termsofuse.bypassNotification": True,
         "browser.preonboarding.enabled": False, "zoom.stealth.fpp.hw_seed": 12345}
PASSES = int(os.environ.get("PASSES", "10"))
PAGE = (pathlib.Path(__file__).parent / "ratio.html").read_bytes()
RESULTS = queue.Queue()
READINGS = ("fine_none", "fine_closed", "fine_open", "fine_calc", "none_calc", "closed_calc", "open_calc", "closed", "closed_fine")
ARMS = ("stock_retail", "stock_headless", "ours_wrapper", "ours_retail")
PAIRS = (("stock_retail", "ours_retail"), ("stock_retail", "ours_wrapper"), ("ours_retail", "ours_wrapper"),
         ("stock_retail", "stock_headless"))
RETAIL_PREFS = {"remote.prefs.recommended": False, "widget.windows.window_occlusion_tracking.enabled": False}
FAMILIES = r"^(javascript|js|dom|browser\.tabs\.remote|security\.sandbox|fission)\."
PREFS_JS = """
const re = new RegExp(arguments[0]), p = Services.prefs, out = {};
for (const n of p.getChildList("")) {
  if (!re.test(n)) continue;
  try {
    const t = p.getPrefType(n);
    out[n] = t === p.PREF_BOOL ? p.getBoolPref(n) : t === p.PREF_INT ? p.getIntPref(n) : p.getStringPref(n);
  } catch (e) { out[n] = "?"; }
}
return JSON.stringify(out);
"""
GETS = []


class NoAnswer(Exception):
    pass


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        GETS.append((time.time(), self.path))
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.end_headers()
        self.wfile.write(PAGE)

    def do_POST(self):
        RESULTS.put(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
        self.send_response(204)
        self.end_headers()

    def log_message(self, *args):
        pass


SEALS = {}


class Sampler:
    """Priority class, power throttling and CPU time of every firefox.exe under `root`, every 0.25 s (Windows only)."""
    PRIORITY = {0x20: "NORMAL", 0x40: "IDLE", 0x80: "HIGH", 0x100: "REALTIME", 0x4000: "BELOW_NORMAL", 0x8000: "ABOVE_NORMAL"}

    def __init__(self, root):
        self.root, self.seen, self.done = root, {}, threading.Event()
        self.thread = threading.Thread(target=self.loop, daemon=True)
        self.thread.start()

    def loop(self):
        import ctypes
        from ctypes import wintypes as w

        class Entry(ctypes.Structure):
            _fields_ = [("dwSize", w.DWORD), ("cntUsage", w.DWORD), ("pid", w.DWORD), ("heap", ctypes.c_size_t),
                        ("module", w.DWORD), ("threads", w.DWORD), ("parent", w.DWORD), ("base", w.LONG),
                        ("flags", w.DWORD), ("exe", w.WCHAR * 260)]

        class Throttle(ctypes.Structure):
            _fields_ = [("version", w.ULONG), ("control", w.ULONG), ("state", w.ULONG)]

        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.CreateToolhelp32Snapshot.restype = w.HANDLE
        k.CreateToolhelp32Snapshot.argtypes = (w.DWORD, w.DWORD)
        k.Process32FirstW.argtypes = k.Process32NextW.argtypes = (w.HANDLE, ctypes.POINTER(Entry))
        k.OpenProcess.restype = w.HANDLE
        k.OpenProcess.argtypes = (w.DWORD, w.BOOL, w.DWORD)
        k.CloseHandle.argtypes = (w.HANDLE,)
        k.GetPriorityClass.restype = w.DWORD
        k.GetPriorityClass.argtypes = (w.HANDLE,)
        k.GetProcessInformation.argtypes = (w.HANDLE, ctypes.c_int, ctypes.c_void_p, w.DWORD)
        k.GetProcessTimes.argtypes = (w.HANDLE,) + (ctypes.POINTER(w.FILETIME),) * 4
        u = ctypes.WinDLL("user32")
        u.GetForegroundWindow.restype = w.HWND
        u.GetWindowThreadProcessId.argtypes = (w.HWND, ctypes.POINTER(w.DWORD))
        while not self.done.wait(0.25):
            snap = k.CreateToolhelp32Snapshot(2, 0)
            entry, rows = Entry(), []
            entry.dwSize = ctypes.sizeof(Entry)
            more = k.Process32FirstW(snap, ctypes.byref(entry))
            while more:
                rows.append((entry.pid, entry.parent, entry.exe.lower()))
                more = k.Process32NextW(snap, ctypes.byref(entry))
            k.CloseHandle(snap)
            tree, grown = {self.root}, True
            while grown:
                new = {p for p, parent, _ in rows if parent in tree} - tree
                tree, grown = tree | new, bool(new)
            front = w.DWORD()
            u.GetWindowThreadProcessId(u.GetForegroundWindow(), ctypes.byref(front))
            front = "tree" if front.value in tree else "other" if front.value else "none"
            for pid, _, exe in rows:
                if pid not in tree or exe != "firefox.exe":
                    continue
                h = k.OpenProcess(0x1000, False, pid)
                if not h:
                    continue
                times = [w.FILETIME() for _ in range(4)]
                k.GetProcessTimes(h, *map(ctypes.byref, times))
                cpu = sum((t.dwHighDateTime << 32) + t.dwLowDateTime for t in times[2:]) / 1e7
                prio = k.GetPriorityClass(h)
                state = Throttle(1, 0, 0)
                if k.GetProcessInformation(h, 4, ctypes.byref(state), ctypes.sizeof(state)):
                    throttle = "control%d/state%d" % (state.control, state.state)
                else:
                    throttle = "error%d" % ctypes.get_last_error()
                k.CloseHandle(h)
                self.seen.setdefault(pid, []).append((cpu, self.PRIORITY.get(prio, str(prio)), throttle, front))

    def stop(self):
        self.done.set()
        self.thread.join()
        if not self.seen:
            return {"prio": {}, "throttle": {}, "front": {}, "busy_cpu_s": 0}
        samples = max(self.seen.values(), key=lambda v: v[-1][0] - v[0][0])
        busy = [s for before, s in zip(samples, samples[1:]) if s[0] - before[0] > 0.1]
        return {"prio": dict(collections.Counter(s[1] for s in busy)), "throttle": dict(collections.Counter(s[2] for s in busy)),
                "front": dict(collections.Counter(s[3] for s in busy)),
                "busy_cpu_s": round(samples[-1][0] - samples[0][0], 2)}


def wait_load(pid, limit, alive):
    sampler = Sampler(pid)
    end = time.time() + limit
    while True:
        try:
            r = RESULTS.get(timeout=1)
            break
        except queue.Empty:
            if time.time() > end or not alive():
                sampler.stop()
                raise NoAnswer
    r.update(sampler.stop())
    return r


def profile_prefs():
    """The prefs of FAMILIES in the profile of the running firefox.exe, as its user.js and prefs.js hold them."""
    lines = subprocess.run(["powershell", "-NoProfile", "-Command",
                            "Get-CimInstance Win32_Process -Filter \"Name='firefox.exe'\" | ForEach-Object CommandLine"],
                           capture_output=True, text=True).stdout
    found = {}
    m = re.search(r'-profile\s+(?:"([^"]+)"|(\S+))', lines)
    if m:
        for name in ("user.js", "prefs.js"):
            f = pathlib.Path(m.group(1) or m.group(2), name)
            if f.is_file():
                text = f.read_text(encoding="utf-8", errors="replace")
                for key, value in re.findall(r'^user_pref\("([^"]+)",\s*(.+)\);\s*$', text, re.M):
                    if re.match(FAMILIES, key):
                        found[key] = json.loads(value)
    return found


def measure_child(mode, binary, url, extra, prefs=None):
    """A launch from a python of the candidate's venv, in a process of its own: `wrapper` (ours) or `retail` (either binary)."""
    python = os.path.abspath(os.environ["PY_candidate79"])
    env = dict(os.environ, **extra)
    dump = os.path.abspath("dump-prefs.json")
    if prefs is not None and mode == "retail":
        env["DUMP_PREFS"] = dump
    failed = True
    with tempfile.TemporaryFile() as said:
        child = subprocess.Popen([python, __file__, mode, binary, url], stdin=subprocess.PIPE, stdout=said,
                                 stderr=subprocess.STDOUT, env=env)
        try:
            r = wait_load(child.pid, 120, lambda: child.poll() is None)
            failed = False
            if prefs is not None and mode == "wrapper":
                prefs.update(profile_prefs())
            return r
        finally:
            try:
                child.stdin.write(b"done\n")
                child.stdin.close()
            except OSError:
                pass
            try:
                child.wait(timeout=90)
            except subprocess.TimeoutExpired:
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(child.pid)], capture_output=True)
                child.wait(timeout=60)
            if prefs is not None and mode == "retail" and os.path.exists(dump):
                prefs.update(json.loads(pathlib.Path(dump).read_text()))
                os.remove(dump)
            if failed:
                said.seek(0)
                print("output of %s: %s" % (mode, said.read()[-2500:].decode("utf-8", "replace")), flush=True)


def open_page(binary, url):
    from invisible_playwright import InvisiblePlaywright
    with InvisiblePlaywright(seed=12345, binary_path=binary, headless=False, timezone="Europe/Rome", locale="en-US") as browser:
        browser.new_page().goto(url, wait_until="commit")
        sys.stdin.readline()


def open_retail(binary, url):
    sys.path.insert(0, os.environ["WRAPPER_TESTS"])
    import webfont_probe
    from _retail_reference import RetailSession
    remove = webfont_probe.remove_launch_log

    def show_then_remove(profile):
        log = webfont_probe.launch_log_path(profile)
        if log.is_file():
            print("browser log: %r" % log.read_bytes()[-1200:], flush=True)
        remove(profile)

    webfont_probe.remove_launch_log = show_then_remove
    with RetailSession(binary, 1.0, prefs=RETAIL_PREFS) as session:
        session.call("content", "WebDriver:Navigate", {"url": url})
        sys.stdin.readline()
        if os.environ.get("DUMP_PREFS"):
            value = session.call("chrome", "WebDriver:ExecuteScript", {"script": PREFS_JS, "args": [FAMILIES]})["value"]
            pathlib.Path(os.environ["DUMP_PREFS"]).write_text(value)


def profile_in(folder):
    pathlib.Path(folder, "user.js").write_text(
        "".join("user_pref(%s, %s);\n" % (json.dumps(k), json.dumps(v)) for k, v in PREFS.items()))
    return folder


def measure_stock(binary, url):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        proc = subprocess.Popen([binary, "-headless", "-no-remote", "-wait-for-browser", "-profile", profile_in(profile), url])
        try:
            return wait_load(proc.pid, 60, lambda: proc.poll() is None)
        finally:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
            proc.wait(timeout=60)


def load(name, arms, url, prefs=None):
    while not RESULTS.empty():
        RESULTS.get_nowait()
    asked = len(GETS)
    try:
        if name == "stock_headless":
            r = measure_stock(arms["stock"], url)
        elif name == "stock_retail":
            r = measure_child("retail", arms["stock"], url, {}, prefs)
        elif name == "ours_retail":
            r = measure_child("retail", arms["candidate79"], url, {}, prefs)
        else:
            if not SEALS:
                SEALS["candidate79"] = os.path.abspath("seal-candidate79.json")
                subprocess.run([os.path.abspath(os.environ["PY_candidate79"]), "-m", "invisible_core", "seal", "--binary",
                                arms["candidate79"], "-o", SEALS["candidate79"]], check=True)
            r = measure_child("wrapper", arms["candidate79"], url, {"INVISIBLE_SEAL_FILE": SEALS["candidate79"]}, prefs)
    except NoAnswer:
        print("NO ANSWER from %s; requests to the page server meanwhile: %s" % (name, [g[1] for g in GETS[asked:]]), flush=True)
        raise
    assert r["seen"]["none"] == 0 and r["seen"]["closed"] == 0 and r["seen"]["open"] > 0, r
    return r


def run(job, out, arms):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % server.server_address[1]
    got = {n: [] for n in ARMS}
    got["trial"] = {n: [] for n in ARMS}
    got["prefs"] = {}
    live, failures = list(ARMS), collections.Counter()

    def save():
        pathlib.Path(out).write_text(json.dumps(got))

    for name in ARMS:
        for turn in range(2):
            prefs = {} if turn == 0 and name != "stock_headless" else None
            try:
                got["trial"][name].append(load(name, arms, url, prefs))
                print("trial", name, json.dumps(got["trial"][name][-1]), flush=True)
            except NoAnswer:
                print("SKIP", name, flush=True)
                live.remove(name)
                break
            if prefs is not None:
                got["prefs"][name] = prefs
                print("prefs of", name, len(prefs), flush=True)
        save()
    for p in range(PASSES):
        k = (job + p) % len(ARMS)
        order = list(ARMS[k:] + ARMS[:k])
        if (job + p // len(ARMS)) % 2:
            order.reverse()
        for name in order:
            if name not in live:
                continue
            try:
                r = load(name, arms, url)
            except NoAnswer:
                failures[name] += 1
                if failures[name] >= 2:
                    print("SKIP", name, flush=True)
                    live.remove(name)
                continue
            r["pass"] = p
            got[name].append(r)
            print(p, name, json.dumps(r), flush=True)
            save()
    missing = {n: PASSES - len(got[n]) for n in ARMS if len(got[n]) < PASSES}
    if missing:
        sys.exit("loads missing: %s" % missing)


def wilcoxon(differences):
    d = [x for x in differences if x != 0]
    n = len(d)
    if not n:
        return 1.0
    order = sorted(range(n), key=lambda i: abs(d[i]))
    ranks, ties, i = [0.0] * n, 0, 0
    while i < n:
        j = i
        while j + 1 < n and abs(d[order[j + 1]]) == abs(d[order[i]]):
            j += 1
        for k in range(i, j + 1):
            ranks[order[k]] = (i + j) / 2 + 1
        ties += (j - i + 1) ** 3 - (j - i + 1)
        i = j + 1
    w = sum(r for r, x in zip(ranks, d) if x > 0)
    var = n * (n + 1) * (2 * n + 1) / 24 - ties / 48
    z = max(abs(w - n * (n + 1) / 4) - 0.5, 0) / math.sqrt(var)
    return math.erfc(z / math.sqrt(2))


def auc(base, other):
    return sum((y > x) + 0.5 * (y == x) for x in base for y in other) / (len(base) * len(other))


def quantile(values, q):
    s = sorted(values)
    at = q * (len(s) - 1)
    lo = int(at)
    return s[lo] + (s[min(lo + 1, len(s) - 1)] - s[lo]) * (at - lo)


def compare(folder):
    jobs, cpus = {}, {}
    for path in sorted(pathlib.Path(folder).rglob("ratio-*.json")):
        job = int(path.stem.split("-")[2])
        jobs[job] = json.loads(path.read_text())
        for meta in pathlib.Path(folder).rglob("meta-*-%d.json" % job):
            cpus[job] = json.loads(meta.read_text())["cpu"]
    every = {arm: [r for _, got in sorted(jobs.items()) for r in got[arm]] for arm in ARMS}
    print("| arm | reading | loads | median | p5 | p95 |")
    print("|---|---|---|---|---|---|")
    for arm in ARMS:
        for key in READINGS:
            v = [r[key] for r in every[arm]]
            if v:
                print("| %s | %s | %d | %.3f | %.3f | %.3f |" % (arm, key, len(v), statistics.median(v), quantile(v, .05), quantile(v, .95)))
    print()
    print("| job | CPU | arm | loads | none | closed | open | calc | none/calc | closed/calc |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    for job, got in sorted(jobs.items()):
        for arm in ARMS:
            if got[arm]:
                med = [statistics.median(r[k] for r in got[arm])
                       for k in ("fine_none", "fine_closed", "fine_open", "fine_calc", "none_calc", "closed_calc")]
                print("| %d | %s | %s | %d | %.2f | %.2f | %.2f | %.2f | %.3f | %.3f |" % (job, cpus.get(job, "?"), arm, len(got[arm]), *med))
    print()
    print("| pair (second against first) | reading | pairs | median rel diff | p | AUC | AUC in one job, median | jobs up/down/zero | verdict |")
    print("|---|---|---|---|---|---|---|---|---|")
    for base, other in PAIRS:
        for key in READINGS:
            pairs, inside = [], []
            for _, got in sorted(jobs.items()):
                first = {r["pass"]: r[key] for r in got[base]}
                both = [(first[r["pass"]], r[key]) for r in got[other] if r["pass"] in first]
                if both:
                    pairs.append([(b - a) / a for a, b in both])
                    inside.append(auc([a for a, _ in both], [b for _, b in both]))
            flat = [x for job in pairs for x in job]
            if not flat:
                continue
            medians = [statistics.median(job) for job in pairs]
            up, down = sum(m > 0 for m in medians), sum(m < 0 for m in medians)
            p, rel = wilcoxon(flat), statistics.median(flat)
            a = auc([r[key] for r in every[base]], [r[key] for r in every[other]])
            different = p < .005 and (a >= .75 or a <= .25) and max(up, down) == len(medians)
            verdict = "DIFFERENT" if different else "SAME" if abs(rel) <= .05 else "UNCLEAR"
            print("| %s vs %s | %s | %d | %+.1f%% | %.2g | %.3f | %.3f | %d/%d/%d | %s |" % (
                other, base, key, len(flat), 100 * rel, p, a, statistics.median(inside), up, down, len(medians) - up - down, verdict))
    print()
    print("| arm | priority of the busy process | power throttling | foreground window | visibility | CPU s, median |")
    print("|---|---|---|---|---|---|")
    for arm in ARMS:
        seen = [collections.Counter(), collections.Counter(), collections.Counter()]
        for r in every[arm]:
            for total, key in zip(seen, ("prio", "throttle", "front")):
                total.update(r[key])
        if every[arm]:
            print("| %s | %s | %s | %s | %s | %.2f |" % (arm, *map(dict, seen), dict(collections.Counter(r["vis"] for r in every[arm])),
                                                        statistics.median(r["busy_cpu_s"] for r in every[arm])))
    prefs = {}
    for _, got in sorted(jobs.items()):
        for arm, values in got["prefs"].items():
            if values:
                prefs.setdefault(arm, values)
    base = prefs.get("stock_retail", {})
    print()
    print("prefs read:", {arm: len(v) for arm, v in prefs.items()})
    print("ours_retail against stock_retail, effective values that differ:")
    mine = prefs.get("ours_retail", {})
    for key in sorted(set(base) | set(mine)) if base and mine else []:
        if base.get(key) != mine.get(key):
            print("  %s: stock %r, ours %r" % (key, base.get(key), mine.get(key)))
    print("set in the profile of ours_wrapper, against stock_retail's effective value:")
    for key, value in sorted(prefs.get("ours_wrapper", {}).items()):
        if base.get(key) != value:
            print("  %s: stock %r, wrapper %r" % (key, base.get(key), value))


if __name__ == "__main__":
    if sys.argv[1] == "compare":
        compare(sys.argv[2])
    elif sys.argv[1] == "wrapper":
        open_page(sys.argv[2], sys.argv[3])
    elif sys.argv[1] == "retail":
        open_retail(sys.argv[2], sys.argv[3])
    else:
        run(int(sys.argv[2]), sys.argv[3], dict(a.split("=", 1) for a in sys.argv[4:]))
