"""Runs inside the VM: start the engine through the published wrapper, open a local page, read what it reads, close, count.

Prints ``LAB-OUTCOME: ok`` (every check held), ``start-failed`` (the launch raised) or ``wrong`` (it started and a check did not hold).
"""
import http.server
import json
import sys
import threading
import time
import traceback

import psutil
from invisible_playwright import InvisiblePlaywright

PAGE = b"""<!doctype html><title>lab</title><canvas id=c width=200 height=40></canvas><h1>local page</h1>"""

READ = """() => {
  const c = document.getElementById('c'), x = c.getContext('2d');
  x.font = '20px Arial'; x.fillText('Windows 10 lab', 4, 24);
  const g = document.createElement('canvas').getContext('webgl');
  const g2 = document.createElement('canvas').getContext('webgl2');
  const e = g && g.getExtension('WEBGL_debug_renderer_info');
  return {userAgent: navigator.userAgent, platform: navigator.platform, oscpu: navigator.oscpu,
          hardwareConcurrency: navigator.hardwareConcurrency, screen: [screen.width, screen.height], dpr: devicePixelRatio,
          canvas2d: c.toDataURL().length, webgl: !!g, webgl2: !!g2,
          renderer: e ? g.getParameter(e.UNMASKED_RENDERER_WEBGL) : null};
}"""


class Page(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(PAGE)))
        self.end_headers()
        self.wfile.write(PAGE)

    def log_message(self, *args):
        pass


def browsers():
    return [p.pid for p in psutil.process_iter(["name"]) if (p.info["name"] or "").lower() == "firefox.exe"]


def main(exe, host_width):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    session = InvisiblePlaywright(seed=4242, binary_path=exe, headless=False, timezone="America/New_York", locale="en-US")
    profile = session._profile
    declared = {"hardwareConcurrency": profile.hardware.concurrency, "renderer": profile.gpu.renderer,
                "panel": [profile.screen.width, profile.screen.height], "dpr": profile.screen.dpr}
    print("declared " + json.dumps(declared), flush=True)
    print("launching", flush=True)
    # Up to the first page loaded, a failure is the browser not starting: the engine can die after the launch returned.
    stage = "launch"
    try:
        browser = session.__enter__()
        stage = "first page"
        page = browser.new_page()
        page.goto("http://127.0.0.1:%d/" % server.server_port)
        stage = "read"
        read = page.evaluate(READ)
        shot = page.screenshot()
        stage = "close"
        session.__exit__(None, None, None)
    except BaseException:
        print(traceback.format_exc()[-3000:], flush=True)
        print("failed at stage: " + stage, flush=True)
        print("LAB-OUTCOME: " + ("start-failed" if stage in ("launch", "first page") else "wrong"), flush=True)
        return
    print("page " + json.dumps(read), flush=True)
    deadline = time.monotonic() + 30
    while browsers() and time.monotonic() < deadline:
        time.sleep(0.5)
    checks = {
        "userAgent": "Windows NT 10.0; Win64; x64" in read["userAgent"] and "Firefox/" in read["userAgent"],
        "platform": read["platform"] == "Win32",
        "oscpu": read["oscpu"] == "Windows NT 10.0; Win64; x64",
        "hardwareConcurrency is the declared one": read["hardwareConcurrency"] == declared["hardwareConcurrency"],
        "screen is not the host one": read["screen"][0] != host_width,
        "renderer is not the host one": bool(read["renderer"]) and read["renderer"].startswith("ANGLE (") and "Basic" not in read["renderer"],
        "canvas 2d": read["canvas2d"] > 100,
        "webgl and webgl2": read["webgl"] and read["webgl2"],
        "screenshot": shot[:8] == b"\x89PNG\r\n\x1a\n" and len(shot) > 1000,
        "no process left": not browsers(),
    }
    print("screenshot %d bytes; processes left %s" % (len(shot), browsers()), flush=True)
    print("failed checks " + json.dumps([name for name, held in checks.items() if not held]), flush=True)
    print("LAB-OUTCOME: " + ("ok" if all(checks.values()) else "wrong"), flush=True)


if __name__ == "__main__":
    main(sys.argv[1], int(sys.argv[2]))
