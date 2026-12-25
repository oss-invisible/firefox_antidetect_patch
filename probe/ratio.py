"""The time of el.shadowRoot on an element with no root, an open root and a closed root: stock Firefox 159, the 79 candidate and the
published firefox-78, alternated inside one job.

Usage: ratio.py run <job index> <out.json> <name>=<firefox binary> ...   |   ratio.py compare <folder of out.json>

THE COMPARISON, written before any number of this probe was read.
- A load is one page load; it gives, per kind of element, the median over 31 rounds of the time of 3,000,000 reads (ns per read), and
  `closed` and `open`, the median over the rounds of that kind's time over the no-root time of the same round.
- Primary reading: `closed`. Secondary: `open`, `ns_none`, `ns_closed`, `ns_open`.
- Pairs: the loads of two arms in the same pass of the same job (same machine, seconds apart). Test: Wilcoxon signed-rank, two-sided,
  normal approximation with tie and continuity correction. Overlap: AUC, the chance that a load of the other arm reads above a load of
  stock (all loads of all jobs of the system; 0.5 = no separation), which is what a page with one load has.
- A page DISTINGUISHES an arm from stock on a system when, on `closed`: p < 0.005 (0.01 over two systems), AND AUC >= 0.75 or <= 0.25,
  AND the median paired difference has the same sign in every job. p < 0.005 without the other two is reported as a mean difference
  that one load does not separate.
- Added after the one-job trial, before the series: the page clock steps by 1 ms (about 6% of a round), so `closed_fine`, `open_fine` and
  `fine_*` take the mean of the middle 21 of the 31 rounds. Secondary readings; the primary reading and the rule are unchanged.
- Positive control: pub78 against stock must be DISTINGUISHES on both systems, otherwise the measure says nothing about candidate79.
"""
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
         "app.update.disabledForTesting": True, "zoom.stealth.fpp.hw_seed": 12345}
PASSES = int(os.environ.get("PASSES", "12"))
PAGE = (pathlib.Path(__file__).parent / "ratio.html").read_bytes()
RESULTS = queue.Queue()
READINGS = ("closed", "open", "ns_none", "ns_closed", "ns_open", "closed_fine", "open_fine", "fine_none", "fine_closed", "fine_open")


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


def measure_ours(name, binary, url):
    # Our builds refuse to start without a declared machine: they are launched the way the product launches them, each with the core and
    # wrapper of its own round (PY_<arm>), a seal of its own build, in a process of its own (the seal is read once per process).
    python = os.path.abspath(os.environ["PY_" + name])
    if name not in SEALS:
        seal = os.path.abspath("seal-%s.json" % name)
        subprocess.run([python, "-m", "invisible_core", "seal", "--binary", binary, "-o", seal], check=True)
        SEALS[name] = seal
    child = subprocess.Popen([python, __file__, "open", binary, url], stdin=subprocess.PIPE,
                             env=dict(os.environ, INVISIBLE_SEAL_FILE=SEALS[name]))
    try:
        return RESULTS.get(timeout=240)
    finally:
        child.stdin.close()
        child.wait(timeout=120)


def open_page(binary, url):
    from invisible_playwright import InvisiblePlaywright
    with InvisiblePlaywright(seed=12345, binary_path=binary, headless=True, timezone="Europe/Rome", locale="en-US") as browser:
        browser.new_page().goto(url, wait_until="commit")
        sys.stdin.read()


def measure(binary, url):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        pathlib.Path(profile, "user.js").write_text(
            "".join("user_pref(%s, %s);\n" % (json.dumps(k), json.dumps(v)) for k, v in PREFS.items()))
        proc = subprocess.Popen([binary, "-headless", "-no-remote", "-wait-for-browser", "-profile", profile, url])
        try:
            return RESULTS.get(timeout=240)
        finally:
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
            else:
                proc.terminate()
            proc.wait(timeout=60)


def run(job, out, arms):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % server.server_address[1]
    names = list(arms)
    got = {n: [] for n in names}
    for p in range(PASSES):
        order = names[(job + p) % len(names):] + names[:(job + p) % len(names)]
        if (job + p // len(names)) % 2:
            order.reverse()
        for name in order:
            r = measure(arms[name], url) if name == "stock" else measure_ours(name, arms[name], url)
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
        _, system, job = path.stem.split("-")
        jobs.setdefault(system, {})[int(job)] = json.loads(path.read_text())
    print("| system | arm | reading | loads | median | p5 | p95 | min | max |")
    print("|---|---|---|---|---|---|---|---|---|")
    for system, per_job in sorted(jobs.items()):
        for arm in ("stock", "candidate79", "pub78"):
            for key in READINGS:
                v = [r[key] for got in per_job.values() for r in got[arm]]
                print("| %s | %s | %s | %d | %.3f | %.3f | %.3f | %.3f | %.3f |" % (
                    system, arm, key, len(v), statistics.median(v), quantile(v, .05), quantile(v, .95), min(v), max(v)))
    print()
    print("| system | against stock | reading | pairs | median diff | p | AUC | jobs up/down/zero | verdict |")
    print("|---|---|---|---|---|---|---|---|---|")
    for system, per_job in sorted(jobs.items()):
        for arm in ("candidate79", "pub78"):
            for key in READINGS:
                pairs = [[b[key] - a[key] for a, b in zip(got["stock"], got[arm])] for _, got in sorted(per_job.items())]
                flat = [x for job in pairs for x in job]
                medians = [statistics.median(job) for job in pairs]
                up, down = sum(m > 0 for m in medians), sum(m < 0 for m in medians)
                p = wilcoxon(flat)
                a = auc([r[key] for got in per_job.values() for r in got["stock"]], [r[key] for got in per_job.values() for r in got[arm]])
                one_sign = max(up, down) == len(medians)
                verdict = ("DISTINGUISHES" if p < .005 and (a >= .75 or a <= .25) and one_sign
                           else "mean difference only" if p < .005 else "no difference shown")
                print("| %s | %s | %s | %d | %+.4f | %.2g | %.3f | %d/%d/%d | %s |" % (
                    system, arm, key, len(flat), statistics.median(flat), p, a, up, down, len(medians) - up - down, verdict))


if __name__ == "__main__":
    if sys.argv[1] == "compare":
        compare(sys.argv[2])
    elif sys.argv[1] == "open":
        open_page(sys.argv[2], sys.argv[3])
    else:
        run(int(sys.argv[2]), sys.argv[3], dict(a.split("=", 1) for a in sys.argv[4:]))
