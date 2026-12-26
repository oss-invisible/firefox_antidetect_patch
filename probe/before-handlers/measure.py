"""How long after its own timestamp does a pointer event reach the first listener of the page?

The page reads it as `performance.now() - event.timeStamp`. One build per run; the job runs the two builds turn and turn about and compares the medians.
The page is 30 nodes deep and cross-origin isolated, so that the clock is at its finest.
It also reads `held` (mouseup.timeStamp - mousedown.timeStamp) and `down_to_up` (the time between the first listeners of the two).
HOLD_MS holds each press that long (0: the client's own), CLICKS and MOVES say how many per turn.

    python measure.py <path to firefox> <out.json>
"""
import json
import os
import statistics
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from invisible_playwright import InvisiblePlaywright

TYPES = ["mousemove", "pointerdown", "mousedown", "mouseup", "click", "held", "down_to_up"]
HOLD_MS = float(os.environ.get("HOLD_MS") or 0)
CLICKS = int(os.environ.get("CLICKS") or 100)
MOVES = int(os.environ.get("MOVES") or 200)
PAGE = b"""<!doctype html><meta charset="utf-8"><title>before the handlers</title><body style="margin:0"><script>
let node = document.body;
for (let i = 0; i < 30; i++) node = node.appendChild(document.createElement("div"));
const button = node.appendChild(document.createElement("button"));
button.style.cssText = "width:600px;height:400px";
window.times = {};
["mousemove", "pointerdown", "mousedown", "mouseup", "click"].forEach(function (type) {
  window.times[type] = [];
  window.addEventListener(type, function (event) { window.times[type].push(performance.now() - event.timeStamp); }, true);
});
let down = {stamp: 0, seen: 0};
window.times.held = [];
window.times.down_to_up = [];
window.addEventListener("mousedown", function (event) { down = {stamp: event.timeStamp, seen: performance.now()}; }, true);
window.addEventListener("mouseup", function (event) {
  window.times.down_to_up.push(performance.now() - down.seen);
  window.times.held.push(event.timeStamp - down.stamp);
}, true);
</script></body>
"""


CHECK = b"""<!doctype html><meta charset="utf-8"><title>a button that takes its icon away</title><body><script>
window.clicks = {pointerdown: 0, mousedown: 0};
for (const type of ["pointerdown", "mousedown"]) {
  const button = document.body.appendChild(document.createElement("button"));
  button.id = type;
  const icon = button.appendChild(document.createElement("span"));
  icon.style.cssText = "display:block;width:200px;height:60px";
  button.addEventListener(type, function () { icon.remove(); });
  button.addEventListener("click", function () { window.clicks[type]++; });
}
</script></body>
"""


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        body = CHECK if self.path == "/check" else PAGE
        self.send_response(200)
        for name, value in (("Content-Type", "text/html"), ("Content-Length", str(len(body))),
                            ("Cross-Origin-Opener-Policy", "same-origin"), ("Cross-Origin-Embedder-Policy", "require-corp")):
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def turn(binary, url):
    with InvisiblePlaywright(seed=42, binary_path=binary, headless=True, humanize=False) as browser:
        page = browser.new_page()
        page.goto(url)
        assert page.evaluate("() => crossOriginIsolated")
        for i in range(MOVES):
            page.mouse.move(50 + i % 40 * 10, 50 + i % 7 * 20)
        for i in range(CLICKS):
            page.mouse.click(60 + i % 40 * 10, 60, delay=HOLD_MS or None)
        times = page.evaluate("() => window.times")
        page.goto(url + "check")
        said = {}
        for kind in ("pointerdown", "mousedown"):
            try:
                page.click("#" + kind, timeout=5000)
                said[kind] = "clicks=%d" % page.evaluate("kind => window.clicks[kind]", kind)
            except Exception as error:
                said[kind] = str(error).splitlines()[0][:120]
    out = {"check": said}
    for kind in TYPES:
        values = sorted(times[kind])
        if not values:
            continue
        out[kind] = {"n": len(values), "median_ms": round(statistics.median(values), 3), "p90_ms": round(values[int(len(values) * 0.9)], 3)}
    return out


def main():
    binary, out = sys.argv[1], sys.argv[2]
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % server.server_address[1]
    try:
        turns = [turn(binary, url) for _ in range(2)]
    finally:
        server.shutdown()
    with open(out, "w", encoding="utf-8") as handle:
        json.dump(turns, handle, indent=1)
    print(json.dumps(turns))


if __name__ == "__main__":
    main()
