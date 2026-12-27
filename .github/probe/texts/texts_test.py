"""Every text of the browser a page can read is that of the official Firefox of the same language.

A session in German, Japanese, Arabic, Brazilian Portuguese or Simplified Chinese: 32 readings of one page, each compared with the official build of that language of the
same Firefox release (archive.mozilla.org, ``win64/<language>/Firefox Setup <v>.exe``), launched with a new profile and no language preference of its own: the build is the
language. Ours is asked for the same language through the ``locale`` of the launch, the road of the product, never through a preference set by the test.

The readings: ``navigator.language``, ``navigator.languages``, the locale of ``Intl.DateTimeFormat``, the ``validationMessage`` of 14 form controls, the width of 11
controls whose labels are Firefox's own, the text of the ``parsererror`` of ``DOMParser``, the title of an image document in a frame, the text of a broken XML document in a
frame, and which ``<text>`` of an SVG ``<switch>`` is drawn. The one thing taken out of them is the host and port of the server, which are not the same for two servers.

A text in another script is as wide on the two roads that start the engine (the served one of `InvisiblePlaywright` and the core's `instance.launch`): the languages of the
session reach the engine's process on both (`LANG`), and a page must not tell which road started it.

Windows reads retail live and writes what it read into the evidence of the job (``retail_records/page_texts_retail_162_<language>.json``). Linux has no retail for
Windows: it compares ours with that record, kept in ``tests/data``, and a missing record is red.

A retail browser that answers in another language than its build, or in English, is no reference: BROKEN CONTROL, no finding about ours.
"""
from __future__ import annotations

import http.server
import json
import struct
import sys
import threading
import time
import zlib
from typing import Any, Callable, Dict, List

import pytest
from _retail_record import keep_reading, kept
from _retail_reference import RetailDriver, RetailSession, localized_executable
from _servers import LocalServer
from _stock_twin import BrokenControl
from _waits import wait_until
from _window_origin import CASES, DEADLINE_S, launch_case

pytestmark = pytest.mark.e2e

CASE = "1920x1080-dpr1.0"
LANGUAGES = ("de", "ja", "ar", "pt-BR", "zh-CN")
READINGS = 32
ENGLISH_REQUIRED = "Please fill out this field."
READ = "document.getElementById('readings').textContent"

PAGE = """<!doctype html><meta charset="utf-8"><title>texts</title><body><pre id="readings" hidden></pre>
<script>
const VALIDATION = {
  required: '<input required>', email: '<input type="email" value="a">', url: '<input type="url" value="a">',
  numberMin: '<input type="number" min="5" value="1">', numberMax: '<input type="number" max="5" value="9">',
  step: '<input type="number" step="3" value="4">', pattern: '<input pattern="[0-9]+" value="a" title="t">',
  checkbox: '<input type="checkbox" required>', radio: '<input type="radio" name="r" required>',
  select: '<select required><option value="">a</option></select>', textarea: '<textarea required></textarea>',
  file: '<input type="file" required>', dateMin: '<input type="date" min="2020-05-20" value="2020-01-01">',
  timeMin: '<input type="time" min="10:00" value="09:00">',
};
const WIDTHS = {
  submit: '<input type="submit">', reset: '<input type="reset">', image: '<input type="image">', file: '<input type="file">',
  fileMany: '<input type="file" multiple>', folder: '<input type="file" webkitdirectory>',
  details: '<details style="display:inline-block"></details>', date: '<input type="date">', time: '<input type="time">',
  datetime: '<input type="datetime-local">', number: '<input type="number">',
};
function add(html) {
  const box = document.createElement('div');
  box.innerHTML = html;
  document.body.appendChild(box);
  return box;
}
const drawn = () => new Promise(done => requestAnimationFrame(() => requestAnimationFrame(done)));
const framed = src => new Promise(done => {
  const frame = document.createElement('iframe');
  frame.onload = () => done(frame.contentDocument);
  frame.src = src;
  document.body.appendChild(frame);
});
const without_server = text => text.split(location.host).join('HOST');
async function read() {
  const r = {
    'navigator.language': navigator.language,
    'navigator.languages': navigator.languages.join(','),
    'Intl locale': new Intl.DateTimeFormat().resolvedOptions().locale,
  };
  for (const [name, html] of Object.entries(VALIDATION)) {
    const box = add(html);
    r['validationMessage ' + name] = box.firstChild.validationMessage;
    box.remove();
  }
  for (const [name, html] of Object.entries(WIDTHS)) {
    const box = add(html);
    await drawn();
    r['width ' + name] = box.firstChild.getBoundingClientRect().width;
    box.remove();
  }
  const broken = new DOMParser().parseFromString('<a><b></a>', 'application/xml');
  r['parsererror'] = without_server(broken.documentElement.textContent);
  r['image document title'] = (await framed('/img.png')).title;
  r['broken XML in a frame'] = without_server((await framed('/bad.xml')).documentElement.textContent);
  const texts = ['de', 'ja', 'ar', 'pt', 'zh'].map(l => '<text y="10" systemLanguage="' + l + '">' + l + '</text>').join('');
  const svg = add('<svg><switch>' + texts + '<text y="10">en</text></switch></svg>');
  await drawn();
  r['svg switch'] = [...svg.querySelectorAll('text')].map(t => t.getBoundingClientRect().width > 0 ? 1 : 0).join('');
  return r;
}
read().then(r => JSON.stringify(r), e => JSON.stringify({error: String(e)}))
  .then(t => { document.getElementById('readings').textContent = t; });
</script>"""


def _png(width: int = 40, height: int = 30) -> bytes:
    """A red rectangle: the title of its image document says its type and size."""
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    rows = b"".join(b"\x00" + b"\xff\x00\x00" * width for _ in range(height))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


#: One text per script, and the same Han text with no `lang` (the page's language is then the session's).
SCRIPTS_PAGE = """<!doctype html><meta charset="utf-8"><title>scripts</title><body><script>
const TEXTS = {'': '直骨角 Hello 123', ja: '日本語の直骨角テキスト Hello 123', 'zh-CN': '中文直骨角文本 Hello 123', 'zh-TW': '繁體中文直骨角 Hello 123',
  ko: '한국어 텍스트 Hello 123', th: 'ภาษาไทยทดสอบ Hello 123', ar: 'اللغة العربية Hello 123', he: 'טקסט בעברית Hello 123'};
const drawn = () => new Promise(done => requestAnimationFrame(() => requestAnimationFrame(done)));
function widths() {
  const out = {};
  for (const [lang, text] of Object.entries(TEXTS)) for (const family of ['serif', 'sans-serif', 'monospace']) {
    const span = document.createElement('span');
    if (lang) span.lang = lang;
    span.style.font = '32px ' + family;
    span.textContent = text;
    document.body.appendChild(span);
    out[(lang || 'no lang') + ' ' + family] = span.getBoundingClientRect().width;
    span.remove();
  }
  return out;
}
(async () => {
  widths();
  await drawn();
  await fetch('/widths', {method: 'POST', body: JSON.stringify(widths())});
})();
</script>"""
SCRIPT_READINGS = 24

ANSWERS = {"/": (PAGE.encode("utf-8"), "text/html; charset=utf-8"), "/img.png": (_png(), "image/png"), "/bad.xml": (b"<a><b></a>", "application/xml"),
           "/scripts": (SCRIPTS_PAGE.encode("utf-8"), "text/html; charset=utf-8")}


class _Site(http.server.BaseHTTPRequestHandler):
    posted: List[bytes] = []

    def do_POST(self):  # noqa: N802
        self.posted.append(self.rfile.read(int(self.headers.get("Content-Length") or 0)))
        self.send_response(200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):  # noqa: N802
        if self.path not in ANSWERS:
            self.send_error(404)
            return
        body, kind = ANSWERS[self.path]
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


@pytest.fixture(scope="module")
def site():
    with LocalServer(("127.0.0.1", 0), _Site) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            yield "http://127.0.0.1:%d/" % server.server_port
        finally:
            server.shutdown()


def _retail_reads(executable: str, url: str) -> Dict[str, Any]:
    with RetailSession(executable, CASES[CASE][0]) as session:
        driver = RetailDriver(session)
        driver.goto(url)
        if not wait_until(lambda: driver.eval(READ), DEADLINE_S, lambda: driver.wait_for_timeout(100)):
            raise BrokenControl("BROKEN CONTROL, no finding about ours: the page of retail read nothing in %d s" % DEADLINE_S)
        return json.loads(driver.eval(READ))


def _ours_reads(firefox_binary: str, language: str, url: str) -> Dict[str, Any]:
    with launch_case(firefox_binary, CASE, locale=language) as browser:
        page = browser.new_page()
        page.goto(url)
        page.wait_for_function(READ, timeout=DEADLINE_S * 1000)
        return json.loads(page.evaluate(READ))


def _check_the_reference(language: str, retail: Dict[str, Any]) -> None:
    if (len(retail) != READINGS or retail.get("navigator.language") != language or retail.get("validationMessage required") in (None, "", ENGLISH_REQUIRED)):
        raise BrokenControl("BROKEN CONTROL, no finding about ours: the retail of %s does not read %d texts in its language: %r" % (language, READINGS, retail))


@pytest.mark.parametrize("language", LANGUAGES)
def test_the_texts_of_a_page_are_those_of_the_localized_retail(firefox_binary, site, language):
    record = "page_texts_retail_162_" + language
    if sys.platform == "win32":
        executable = localized_executable(language)
        retail = _retail_reads(executable, site)
        _check_the_reference(language, retail)
        keep_reading(record, {}, retail, executable)        # before ours is read: a red run leaves the record in its evidence too
    else:
        stored = kept(record)
        if stored is None:
            raise BrokenControl("BROKEN CONTROL, no finding about ours: tests/data/%s.json is not there; a Windows leg of this test writes it in its evidence" % record)
        retail = stored["reading"]
        _check_the_reference(language, retail)

    ours = _ours_reads(firefox_binary, language, site)

    differing = ["%s: retail %r, ours %r" % (name, retail.get(name), ours.get(name)) for name in sorted(set(retail) | set(ours)) if retail.get(name) != ours.get(name)]
    assert not differing, "%d of the %d readings in %s are not those of retail:\n%s" % (len(differing), READINGS, language, "\n".join(differing))
    assert len(ours) == READINGS, "ours read %d texts, not %d: %r" % (len(ours), READINGS, ours)
    if sys.platform == "win32":
        stale = kept(record)
        assert stale is None or stale["reading"] == retail, "tests/data/%s.json is not what retail reads here: take the file of this run's evidence" % record


def _widths(goto: Callable[[str], Any], site: str) -> Dict[str, float]:
    _Site.posted.clear()
    goto(site + "scripts")
    if not wait_until(lambda: _Site.posted, DEADLINE_S, lambda: time.sleep(0.1)):
        raise BrokenControl("BROKEN CONTROL, no finding about ours: the page posted no widths in %d s" % DEADLINE_S)
    return json.loads(_Site.posted[0])


@pytest.mark.parametrize("language", ("en-US", "ja"))
def test_a_text_in_any_script_is_as_wide_on_the_direct_road_as_on_the_served_one(firefox_binary, site, language):
    from invisible_core.juggler import instance

    session = launch_case(firefox_binary, CASE, locale=language)
    with session as browser:
        served = _widths(browser.new_page().goto, site)
        # The direct road gets what the session handed the served one: the same prefs, the same environment (so the same hidden screen) and a window.
        prefs = session._build_prefs()
        direct_browser = instance.launch(firefox_binary, prefs=prefs, env=session._build_env(prefs), headless=False, exit=None, seed=session.seed)
        try:
            page = direct_browser.new_context().new_page()
            direct = _widths(lambda url: page.lifecycle.goto(url, until="load", timeout=DEADLINE_S), site)
        finally:
            direct_browser.close()

    assert len(served) == len(direct) == SCRIPT_READINGS, (served, direct)
    differing = ["%s: served %r, direct %r" % (name, served[name], direct.get(name)) for name in sorted(served) if served[name] != direct.get(name)]
    assert not differing, "%d of the %d widths of a %s session differ between the two roads:\n%s" % (len(differing), SCRIPT_READINGS, language, "\n".join(differing))
