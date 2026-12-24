"""The time of el.shadowRoot on a closed root over an element with no root, in three browsers, in one job.

Usage: ratio.py run <job index> <out.json> <name>=<firefox binary> ...   |   ratio.py summary <folder of out.json>
"""
import http.server
import json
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
PASSES = 4
PAGE = (pathlib.Path(__file__).parent / "ratio.html").read_bytes()
RESULTS = queue.Queue()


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


def measure_ours(binary, url):
    # Our builds refuse to start without a declared machine: they are launched the way the product launches them, each with a seal of
    # its own build, in a process of its own (the seal is read once per process).
    if binary not in SEALS:
        seal = os.path.abspath("seal-%d.json" % len(SEALS))
        subprocess.run([sys.executable, "-m", "invisible_core", "seal", "--binary", binary, "-o", seal], check=True)
        SEALS[binary] = seal
    child = subprocess.Popen([sys.executable, __file__, "open", binary, url], stdin=subprocess.PIPE,
                             env=dict(os.environ, INVISIBLE_SEAL_FILE=SEALS[binary]))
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
            r = (measure if name == "stock" else measure_ours)(arms[name], url)
            assert r["seen"]["none"] == 0 and r["seen"]["closed"] == 0 and r["seen"]["open"] > 0, r
            got[name].append(r)
            print(p, name, json.dumps(r), flush=True)
    pathlib.Path(out).write_text(json.dumps(got))


def summary(folder):
    rows = {}
    for path in sorted(pathlib.Path(folder).rglob("*.json")):
        system = path.stem.split("-")[0]
        for arm, results in json.loads(path.read_text()).items():
            for key in ("closed", "open", "ns_none"):
                rows.setdefault((system, arm, key), []).append(statistics.median(r[key] for r in results))
    print("| system | arm | reading | jobs | median | min | max |")
    print("|---|---|---|---|---|---|---|")
    for (system, arm, key), values in sorted(rows.items(), key=lambda kv: (kv[0][0], kv[0][2], kv[0][1])):
        print("| %s | %s | %s | %d | %.3f | %.3f | %.3f |" % (
            system, arm, key, len(values), statistics.median(values), min(values), max(values)))


if __name__ == "__main__":
    if sys.argv[1] == "summary":
        summary(sys.argv[2])
    elif sys.argv[1] == "open":
        open_page(sys.argv[2], sys.argv[3])
    else:
        run(int(sys.argv[2]), sys.argv[3], dict(a.split("=", 1) for a in sys.argv[4:]))
