"""Windows bench check: are the loops of the 79 candidate faster than stock's because of the way stock was started?

Arms: `stock_window`, stock Firefox 159 with a real window on a hidden desktop made and entered the way the product does it for ours
(invisible_core's virtual desktop and its own spawner, -wait-for-browser -foreground); `stock_headless`, stock with -headless as in
run 51819457220; `candidate79`, ours, launched by its wrapper.

Usage: ratio.py run <job index> <out.json> <name>=<firefox binary> ...   |   ratio.py compare <folder of out.json>

THE RULE, written before any number of this run was read.
- Readings per load: `fine_none`, `fine_closed`, `fine_open`, `fine_calc` (ns per turn, mean of the middle 21 of 31 rounds; `calc` is
  integer arithmetic with no DOM, same number of turns); `none_calc`, `closed_calc`, `open_calc` (DOM time over pure computation);
  `closed` and `closed_fine` (closed root over no root, as before).
- Pairs: loads in the same pass of the same job. Wilcoxon signed-rank two-sided; AUC over single loads; median relative difference.
- DIFFERENT: p < 0.005 AND AUC >= 0.75 or <= 0.25 AND the same sign in every job. SAME: not DIFFERENT and median relative difference
  within 5%. Otherwise UNCLEAR.
- Reading: stock_window SAME as candidate79 = the bench, closed. candidate79 DIFFERENT from stock_window also on the DOM over calc
  ratios = a true difference a page can read, for the 80 list. DIFFERENT on the times only, ratios SAME = speed of the process
  (machine or priority).
- Control: candidate79 against stock_headless must show the gap of run 51819457220 again (DIFFERENT, lower, on fine_none).
- From outside, during each load: priority class and power throttling (control and state mask) of the firefox.exe of the tree that
  burns the most CPU (the content process running the loops), sampled every 0.25 s while it is busy.
"""
import collections
import http.server
import json
import math
import os
import pathlib
import queue
import statistics
import subprocess
import sys
import tempfile
import threading

PREFS = {"browser.shell.checkDefaultBrowser": False, "browser.startup.homepage_override.mstone": "ignore",
         "browser.aboutwelcome.enabled": False, "datareporting.policy.dataSubmissionEnabled": False,
         "app.update.disabledForTesting": True, "termsofuse.bypassNotification": True,
         "browser.preonboarding.enabled": False, "zoom.stealth.fpp.hw_seed": 12345}
PASSES = int(os.environ.get("PASSES", "12"))
PAGE = (pathlib.Path(__file__).parent / "ratio.html").read_bytes()
RESULTS = queue.Queue()
READINGS = ("fine_none", "fine_closed", "fine_open", "fine_calc", "none_calc", "closed_calc", "open_calc", "closed", "closed_fine")
ARMS = ("stock_window", "stock_headless", "candidate79")


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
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
                self.seen.setdefault(pid, []).append((cpu, self.PRIORITY.get(prio, str(prio)), throttle))

    def stop(self):
        self.done.set()
        self.thread.join()
        if not self.seen:
            return {"prio": {}, "throttle": {}, "busy_cpu_s": 0}
        samples = max(self.seen.values(), key=lambda v: v[-1][0] - v[0][0])
        busy = [s for before, s in zip(samples, samples[1:]) if s[0] - before[0] > 0.1]
        return {"prio": dict(collections.Counter(s[1] for s in busy)), "throttle": dict(collections.Counter(s[2] for s in busy)),
                "busy_cpu_s": round(samples[-1][0] - samples[0][0], 2)}


def wait_load(child_pid):
    sampler = Sampler(child_pid)
    try:
        r = RESULTS.get(timeout=240)
    finally:
        proc = sampler.stop()
    r.update(proc)
    return r


def in_child(name, mode, binary, url, env):
    """Our builds, and stock with a window, are launched from a python of the candidate's venv, in a process of its own."""
    child = subprocess.Popen([os.path.abspath(os.environ["PY_candidate79"]), __file__, mode, binary, url],
                             stdin=subprocess.PIPE, env=env)
    try:
        return wait_load(child.pid)
    finally:
        child.stdin.close()
        child.wait(timeout=120)


def measure_ours(name, binary, url):
    if name not in SEALS:
        seal = os.path.abspath("seal-%s.json" % name)
        subprocess.run([os.path.abspath(os.environ["PY_" + name]), "-m", "invisible_core", "seal", "--binary", binary, "-o", seal],
                       check=True)
        SEALS[name] = seal
    return in_child(name, "open", binary, url, dict(os.environ, INVISIBLE_SEAL_FILE=SEALS[name]))


def open_page(binary, url):
    from invisible_playwright import InvisiblePlaywright
    with InvisiblePlaywright(seed=12345, binary_path=binary, headless=True, timezone="Europe/Rome", locale="en-US") as browser:
        browser.new_page().goto(url, wait_until="commit")
        sys.stdin.read()


def profile_in(folder):
    pathlib.Path(folder, "user.js").write_text(
        "".join("user_pref(%s, %s);\n" % (json.dumps(k), json.dumps(v)) for k, v in PREFS.items()))
    return folder


def open_window(binary, url):
    """Stock with a window, on the desktop and by the spawner the product uses for ours."""
    from invisible_core._headless import make_virtual_display
    from invisible_core.juggler.connection import _spawn_windows
    desktop = make_virtual_display()
    desktop.start()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        env = dict(os.environ, **desktop.launch_env())
        _, _, proc = _spawn_windows(binary, ["-no-remote", "-wait-for-browser", "-foreground", "-profile", profile_in(profile), url], env)
        threading.Thread(target=proc.stdout.read, daemon=True).start()
        try:
            sys.stdin.read()
        finally:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
            proc.wait(timeout=60)
    desktop.stop()


def measure_headless(binary, url):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        proc = subprocess.Popen([binary, "-headless", "-no-remote", "-wait-for-browser", "-profile", profile_in(profile), url])
        try:
            return wait_load(proc.pid)
        finally:
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
            proc.wait(timeout=60)


def run(job, out, arms):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % server.server_address[1]
    binaries = {"stock_window": arms["stock"], "stock_headless": arms["stock"], "candidate79": arms["candidate79"]}
    got = {n: [] for n in ARMS}
    for p in range(PASSES):
        order = list(ARMS[(job + p) % 3:] + ARMS[:(job + p) % 3])
        if (job + p // 3) % 2:
            order.reverse()
        for name in order:
            if name == "candidate79":
                r = measure_ours(name, binaries[name], url)
            elif name == "stock_window":
                r = in_child(name, "window", binaries[name], url, dict(os.environ))
            else:
                r = measure_headless(binaries[name], url)
            assert r["seen"]["none"] == 0 and r["seen"]["closed"] == 0 and r["seen"]["open"] > 0, r
            got[name].append(r)
            print(p, name, json.dumps(r), flush=True)
            pathlib.Path(out).write_text(json.dumps(got))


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
    jobs = {}
    for path in sorted(pathlib.Path(folder).rglob("ratio-*.json")):
        jobs[int(path.stem.split("-")[2])] = json.loads(path.read_text())
    every = {arm: [r for _, got in sorted(jobs.items()) for r in got[arm]] for arm in ARMS}
    print("| arm | reading | loads | median | p5 | p95 |")
    print("|---|---|---|---|---|---|")
    for arm in ARMS:
        for key in READINGS:
            v = [r[key] for r in every[arm]]
            print("| %s | %s | %d | %.3f | %.3f | %.3f |" % (arm, key, len(v), statistics.median(v), quantile(v, .05), quantile(v, .95)))
    print()
    print("| pair (second against first) | reading | pairs | median rel diff | p | AUC | jobs up/down/zero | verdict |")
    print("|---|---|---|---|---|---|---|---|")
    for base, other in (("stock_window", "candidate79"), ("stock_window", "stock_headless"), ("stock_headless", "candidate79")):
        for key in READINGS:
            pairs = [[(b[key] - a[key]) / a[key] for a, b in zip(got[base], got[other])] for _, got in sorted(jobs.items())]
            flat = [x for job in pairs for x in job]
            medians = [statistics.median(job) for job in pairs]
            up, down = sum(m > 0 for m in medians), sum(m < 0 for m in medians)
            p, rel = wilcoxon(flat), statistics.median(flat)
            a = auc([r[key] for r in every[base]], [r[key] for r in every[other]])
            different = p < .005 and (a >= .75 or a <= .25) and max(up, down) == len(medians)
            verdict = "DIFFERENT" if different else "SAME" if abs(rel) <= .05 else "UNCLEAR"
            print("| %s vs %s | %s | %d | %+.1f%% | %.2g | %.3f | %d/%d/%d | %s |" % (
                other, base, key, len(flat), 100 * rel, p, a, up, down, len(medians) - up - down, verdict))
    print()
    print("| arm | priority of the busy process (samples) | power throttling (samples) | visibility | CPU s, median |")
    print("|---|---|---|---|---|")
    for arm in ARMS:
        prio, throttle = collections.Counter(), collections.Counter()
        for r in every[arm]:
            prio.update(r["prio"])
            throttle.update(r["throttle"])
        print("| %s | %s | %s | %s | %.2f |" % (arm, dict(prio), dict(throttle), dict(collections.Counter(r["vis"] for r in every[arm])),
                                                 statistics.median(r["busy_cpu_s"] for r in every[arm])))


if __name__ == "__main__":
    if sys.argv[1] == "compare":
        compare(sys.argv[2])
    elif sys.argv[1] == "open":
        open_page(sys.argv[2], sys.argv[3])
    elif sys.argv[1] == "window":
        open_window(sys.argv[2], sys.argv[3])
    else:
        run(int(sys.argv[2]), sys.argv[3], dict(a.split("=", 1) for a in sys.argv[4:]))
