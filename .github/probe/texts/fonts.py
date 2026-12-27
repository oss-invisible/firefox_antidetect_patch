"""Which font draws the words Firefox writes into a control, on retail and on ours, on the same machine (probe, never merged).

A page with no `lang` reads, for each control: its width, its computed font, and for a list of strings the canvas metrics in that font; then the same strings in each
named family. A string whose metrics in the control's font equal those in a family is drawn by that family (or by one with the same outlines).

The page posts what it read to its own server, so retail needs no driver: the browser is started on the URL and its processes are ended when the page has answered."""
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

LANGS = ("ja", "zh-CN", "ar")
WAIT_S = 180

PAGE = """<!doctype html><meta charset="utf-8"><title>f486</title><body><pre id="readings" hidden></pre>
<script>
const ELEMENTS = {
  details: '<details style="display:inline-block"></details>', image: '<input type="image">', date: '<input type="date">',
  time: '<input type="time">', datetime: '<input type="datetime-local">', number: '<input type="number">', text: '<input>',
  submit: '<input type="submit">',
};
const FAMILIES = ['Segoe UI', 'Tahoma', 'Arial', 'Microsoft Sans Serif', 'Times New Roman', 'Courier New', 'Consolas', 'Calibri',
  'Segoe UI Symbol', 'MS Gothic', 'MS PGothic', 'MS UI Gothic', 'MS Mincho', 'Meiryo', 'Meiryo UI', 'Yu Gothic', 'Yu Gothic UI', 'Yu Mincho',
  'SimSun', 'NSimSun', 'Microsoft YaHei', 'Microsoft YaHei UI', 'DengXian', 'MingLiU', 'PMingLiU', 'Microsoft JhengHei',
  'Microsoft JhengHei UI', 'Malgun Gothic', 'Sakkal Majalla', 'Simplified Arabic', 'Traditional Arabic', 'Arabic Typesetting'];
const STRINGS = ['年', '月', '日', '年月日', '/', ':', ' ', '0', '00', '0000', '--', '----', 'yyyy', 'mm', 'dd', 'aa', '午前', '午後', '上午',
  '下午', '時', '分', '詳細', '詳細情報', 'クエリ送信', 'クエリー送信', '提交查询', 'تفاصيل', 'التفاصيل', 'إرسال', 'إرسال الاستعلام',
  'Details', 'Submit Query', 'mmmmwwwwiiii'];
const STRIKES = ['MS Gothic', 'MS PGothic', 'MS UI Gothic', 'MS Mincho', 'SimSun', 'NSimSun', 'MingLiU', 'PMingLiU', 'Meiryo', 'Yu Gothic',
  'Microsoft YaHei', 'Microsoft JhengHei', 'Malgun Gothic', 'Arial'];
const SIZES = [6, 7, 8, 9, 10, 11, 12, 12.5, 13, 13.333, 13.5, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 26, 28, 32];
const r3 = v => Math.round(v * 1000) / 1000;
const ctx = document.createElement('canvas').getContext('2d');
function measure(font, text) {
  ctx.font = font;
  const m = ctx.measureText(text);
  return [m.width, m.actualBoundingBoxLeft, m.actualBoundingBoxRight, m.actualBoundingBoxAscent, m.actualBoundingBoxDescent].map(r3);
}
const drawn = () => new Promise(done => requestAnimationFrame(() => requestAnimationFrame(done)));
function add(html, lang) {
  const box = document.createElement('div');
  if (lang) box.lang = lang;
  box.innerHTML = html;
  document.body.appendChild(box);
  return box;
}
async function read() {
  const r = {language: navigator.language, languages: navigator.languages.join(','), dpr: devicePixelRatio,
    intl: new Intl.DateTimeFormat().resolvedOptions().locale, calendar: new Intl.DateTimeFormat().resolvedOptions().calendar,
    numbering: new Intl.DateTimeFormat().resolvedOptions().numberingSystem, shown: new Date(2026, 11, 27).toLocaleDateString(),
    widths: {}, computed: {}, inControl: {}, families: {}, generic: {}, strikes: {}};
  for (const [name, html] of Object.entries(ELEMENTS)) {
    for (const lang of ['', 'en-US', 'ja', 'zh-CN', 'ar']) {
      const box = add(html, lang);
      await drawn();
      const el = box.firstChild, rect = el.getBoundingClientRect(), key = lang ? name + ' lang=' + lang : name;
      r.widths[key] = [r3(rect.width), r3(rect.height)];
      if (!lang) {
        const cs = getComputedStyle(el);
        r.computed[name] = {family: cs.fontFamily, size: cs.fontSize, weight: cs.fontWeight, padding: cs.padding, border: cs.borderWidth};
        const font = cs.fontWeight + ' ' + cs.fontSize + ' ' + cs.fontFamily;
        r.inControl[name] = Object.fromEntries(STRINGS.map(s => [s, measure(font, s)]));
      }
      box.remove();
    }
  }
  const size = r.computed.date.size;
  const probe = 'mmmmwwwwiiii0123';
  for (const family of FAMILIES) {
    const present = ['monospace', 'serif', 'sans-serif'].some(g => measure('72px "' + family + '", ' + g, probe)[0] !== measure('72px ' + g, probe)[0]);
    r.families[family] = {present, strings: Object.fromEntries(STRINGS.map(s => [s, measure('400 ' + size + ' "' + family + '"', s)]))};
  }
  for (const lang of ['', 'ja', 'zh-CN', 'ar']) {
    for (const family of ['serif', 'sans-serif', 'monospace', 'system-ui']) {
      for (const s of ['年月日午前', 'التفاصيل', 'mmmmwwwwiiii']) {
        const span = add('<span style="font: 64px ' + family + '; white-space: pre">' + s + '</span>', lang);
        await drawn();
        const rect = span.firstChild.getBoundingClientRect();
        r.generic[(lang || '-') + ' ' + family + ' ' + s] = [r3(rect.width), r3(rect.height)];
        span.remove();
      }
    }
  }
  for (const family of STRIKES) {
    if (!(r.families[family] || {}).present) continue;
    r.strikes[family] = {};
    for (const size of SIZES) {
      const box = add('<span style="white-space: pre">0000aaWW年年</span>', '');
      box.firstChild.style.font = size + 'px "' + family + '"';
      await drawn();
      const rect = box.firstChild.getBoundingClientRect();
      r.strikes[family][size] = {canvas: ['0', 'a', 'W', '年'].map(s => measure('400 ' + size + 'px "' + family + '"', s)[0]),
        span: [r3(rect.width), r3(rect.height)]};
      box.remove();
    }
  }
  return r;
}
read().then(r => JSON.stringify(r), e => JSON.stringify({error: String(e) + ' ' + e.stack}))
  .then(t => { document.getElementById('readings').textContent = t; return fetch('/done', {method: 'POST', body: t}); });
</script>"""

POSTED = []
ANSWERED = threading.Event()


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = PAGE.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        POSTED.append(self.rfile.read(int(self.headers["Content-Length"])).decode("utf-8"))
        self.send_response(204)
        self.end_headers()
        ANSWERED.set()

    def log_message(self, *args):
        pass


def ours(url, lang):
    sys.path.insert(0, os.environ["WRAPPER_TESTS"])
    from _window_origin import DEADLINE_S, launch_case

    with launch_case(os.environ["FF_ENGINE"], "1920x1080-dpr1.0", locale=lang) as browser:
        page = browser.new_page()
        page.goto(url)
        read = "document.getElementById('readings').textContent"
        page.wait_for_function(read, timeout=DEADLINE_S * 1000)
        return json.loads(page.evaluate(read))


def retail(url, lang):
    import psutil

    work = Path(os.environ["RETAIL_ROOT"]) / lang
    exe = work / json.loads((work / "build.json").read_text(encoding="utf-8"))["binary"]
    profile = tempfile.mkdtemp(prefix="f486-retail-")
    prefs = {"browser.shell.checkDefaultBrowser": False, "browser.aboutwelcome.enabled": False, "browser.startup.page": 0,
             "startup.homepage_welcome_url": "", "startup.homepage_override_url": "", "browser.startup.homepage_override.mstone": "ignore",
             "datareporting.policy.dataSubmissionPolicyBypassNotification": True, "toolkit.telemetry.reportingpolicy.firstRun": False,
             "app.update.auto": False, "app.update.checkInstallTime": False, "layout.css.devPixelsPerPx": "1.0"}
    Path(profile, "user.js").write_text("".join("user_pref(%s, %s);\n" % (json.dumps(k), json.dumps(v)) for k, v in prefs.items()), encoding="utf-8")
    POSTED.clear()
    ANSWERED.clear()
    process = subprocess.Popen([str(exe), "-no-remote", "-profile", profile, url])
    try:
        if not ANSWERED.wait(WAIT_S):
            raise RuntimeError("the page posted nothing in %d s" % WAIT_S)
        return json.loads(POSTED[0])
    finally:
        # The launcher process may have ended: the browser processes of this run are those that name this profile.
        mine = []
        for found in psutil.process_iter(["pid", "cmdline"]):
            if profile in " ".join(found.info["cmdline"] or []):
                mine.append(found)
        for found in list(mine):
            try:
                mine += found.children(recursive=True)
            except psutil.Error:
                pass
        if process.poll() is None:
            mine.append(psutil.Process(process.pid))
        for found in mine:
            try:
                found.kill()
            except psutil.Error:
                pass
        psutil.wait_procs(mine, timeout=30)
        shutil.rmtree(profile, ignore_errors=True)


CULTURES = {"ja": "ja-JP", "zh-CN": "zh-CN", "ar": "ar-SA"}


def powershell(command):
    return subprocess.run(["powershell", "-NoProfile", "-Command", command], check=True, capture_output=True, text=True).stdout.strip()


def retail_culture(url, lang):
    """Retail on the same runner with the Windows regional format of its language (a new process reads it, no restart)."""
    before = powershell("[System.Globalization.CultureInfo]::CurrentCulture.Name")
    powershell("Set-Culture " + CULTURES[lang])
    try:
        print("CULTURE", lang, "seen by a new process:", powershell("[System.Globalization.CultureInfo]::CurrentCulture.Name"))
        return retail(url, lang)
    finally:
        powershell("Set-Culture " + before)


def drawn_like(got, control, text):
    """The families whose metrics for `text` equal those of the control's font."""
    of_control = got["inControl"][control][text]
    return [f for f, v in got["families"].items() if v["present"] and v["strings"][text] == of_control]


def report(name, got):
    print("ARM", name, "languages", got["languages"], "dpr", got["dpr"], "intl", got["intl"], got["calendar"], got["numbering"], ascii(got["shown"]))
    print("WIDTHS", name, {k: v[0] for k, v in got["widths"].items() if "lang=" not in k})
    for control in ("date", "details", "image"):
        c = got["computed"][control]
        print("COMPUTED", name, control, ascii(c["family"]), c["size"], c["padding"])
    for control, texts in (("date", ("年", "月", "日", "/", "0000", "yyyy")), ("time", ("午前", ":", "00")),
                           ("details", ("تفاصيل", "詳細", "詳細情報")), ("image", ("إرسال الاستعلام", "クエリ送信", "提交查询"))):
        for text in texts:
            print("DRAWN", name, control, ascii(text), got["inControl"][control][text][0], drawn_like(got, control, text)[:5])
    print("PRESENT", name, [f for f, v in got["families"].items() if v["present"]])


def host_fonts():
    if sys.platform != "win32":
        return None
    import winreg

    names = []
    for root in (winreg.HKEY_LOCAL_MACHINE, winreg.HKEY_CURRENT_USER):
        try:
            with winreg.OpenKey(root, r"SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts") as key:
                for i in range(winreg.QueryInfoKey(key)[1]):
                    value = winreg.EnumValue(key, i)
                    names.append("%s = %s" % (value[0], value[1]))
        except OSError:
            pass
    return sorted(names)


def main():
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % server.server_port
    out = {"host fonts": host_fonts()}
    package = Path(os.environ["FF_ENGINE"]).parent / "fonts"
    out["package fonts"] = sorted(str(p.relative_to(package)) for p in package.rglob("*") if p.is_file()) if package.is_dir() else None
    print("FONTS host=%s package=%s" % (out["host fonts"] and len(out["host fonts"]), out["package fonts"] and len(out["package fonts"])))
    arms = [("ours", ours)] + ([("retail", retail), ("retailculture", retail_culture)] if os.environ.get("RETAIL_ROOT") else [])
    for lang in LANGS:
        for kind, how in arms:
            name = kind + "-" + lang
            try:
                out[name] = how(url, lang)
                if "error" in out[name]:
                    raise RuntimeError(out[name]["error"])
                report(name, out[name])
            except Exception as error:  # the other arms are still worth reading
                print("ARM", name, "FAILED", ascii(str(error))[:900])
    server.shutdown()
    with open("readings-fonts.json", "w", encoding="utf-8") as fh:
        json.dump(out, fh, ensure_ascii=False, indent=1)


main()
