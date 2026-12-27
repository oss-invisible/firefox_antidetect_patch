"""Start-up time of the same engine with and without the languages in its omni.ja, on the same machine, interleaved."""
import http.server
import json
import os
import statistics
import threading
import time

from invisible_playwright import InvisiblePlaywright

ARMS = {"plain": os.environ["FF_PLAIN"], "languages": os.environ["FF_LANGS"]}
LOCALES = ["en-US", "de-DE"]
PAGE = "data:text/html,<form><input required></form>"
RUNS = int(os.environ.get("RUNS", "30"))


def one(binary, locale):
    start = time.perf_counter()
    with InvisiblePlaywright(seed=42, locale=locale, binary_path=binary, headless=True, humanize=False) as browser:
        entered = time.perf_counter()
        page = browser.new_page()
        page.goto(PAGE)
        message = page.eval_on_selector("input", "e => e.validationMessage")
        done = time.perf_counter()
    return {"total": done - start, "launch": entered - start, "page": done - entered}, message


READ = """() => { const d = new DOMParser().parseFromString('<a', 'text/xml');
  return {validation: document.querySelector('input').validationMessage, parsererror: d.documentElement.textContent.slice(0, 160),
          language: navigator.language, languages: navigator.languages.join(','),
          intl: Intl.DateTimeFormat().resolvedOptions().locale, number: new Intl.NumberFormat().format(1234567.5),
          date: new Date(0).toLocaleDateString()} }"""
WORKER = """() => new Promise(resolve => { const w = new Worker('/w.js'); w.onmessage = e => resolve(e.data); })"""
W_JS = b"""postMessage({language: navigator.language, languages: navigator.languages.join(','),
  intl: Intl.DateTimeFormat().resolvedOptions().locale, number: new Intl.NumberFormat().format(1234567.5),
  date: new Date(0).toLocaleDateString()})"""
FORM = b"<!doctype html><meta charset=utf-8><form><input required></form>"


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        port = self.server.server_address[1]
        if self.path == "/w.js":
            body, kind = W_JS, "text/javascript"
        elif self.path == "/top":
            body, kind = FORM + b'<iframe src="http://localhost:%d/child"></iframe>' % port, "text/html"
        else:
            body, kind = FORM, "text/html"
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def readings():
    """What a page reads through its document, a frame of another site and a worker, per arm and locale."""
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    out = {}
    for arm, binary in ARMS.items():
        for loc in LOCALES:
            with InvisiblePlaywright(seed=42, locale=loc, binary_path=binary, headless=True, humanize=False) as browser:
                page = browser.new_page()
                page.goto("http://127.0.0.1:%d/top" % server.server_address[1])
                frame = next(f for f in page.frames if "localhost" in f.url)
                frame.wait_for_selector("input")
                row = {"top": page.evaluate(READ), "frame_of_another_site": frame.evaluate(READ), "worker": page.evaluate(WORKER)}
            out["%s %s" % (arm, loc)] = row
            print("READING", arm, loc, json.dumps(row))
    server.shutdown()
    with open("readings.json", "w", encoding="utf-8") as fh:
        json.dump(out, fh)


def main():
    readings()
    for binary in ARMS.values():  # one launch per arm, not counted
        one(binary, "en-US")
    times = {(arm, loc): [] for arm in ARMS for loc in LOCALES}
    messages = {}
    for i in range(RUNS):
        order = list(ARMS) if i % 2 == 0 else list(reversed(ARMS))
        for loc in LOCALES:
            for arm in order:
                seconds, messages[(arm, loc)] = one(ARMS[arm], loc)
                times[(arm, loc)].append(seconds)
    out = []
    for loc in LOCALES:
        for key in ("total", "launch", "page"):
            med = {arm: statistics.median(t[key] for t in times[(arm, loc)]) for arm in ARMS}
            paired = [b[key] / a[key] - 1 for a, b in zip(times[("plain", loc)], times[("languages", loc)])]
            row = {"locale": loc, "what": key, "plain_median_s": round(med["plain"], 3), "languages_median_s": round(med["languages"], 3),
                   "delta_of_medians_pct": round(100 * (med["languages"] / med["plain"] - 1), 1),
                   "median_of_paired_pct": round(100 * statistics.median(paired), 1), "runs": RUNS}
            out.append(row)
            print("STARTUP", json.dumps(row))
    for (arm, loc), message in messages.items():
        print("MESSAGE", arm, loc, ascii(message))
    with open("startup.json", "w", encoding="utf-8") as fh:
        json.dump({"rows": out, "times": {f"{a} {l}": v for (a, l), v in times.items()}}, fh)


main()
