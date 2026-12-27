"""The 32 readings of the page-texts test, ours on the engine given by FF_ENGINE, against the retail records read on Windows.

The page, the server and the records come from that test (texts_test.py, retail_<language>.json). One arm per run, named by argv[1]."""
import http.server
import json
import os
import struct
import sys
import threading
import zlib
from pathlib import Path
from typing import List

HERE = Path(__file__).resolve().parent
sys.path.insert(0, os.environ["WRAPPER_TESTS"])
from _window_origin import DEADLINE_S, launch_case  # noqa: E402

CASE = "1920x1080-dpr1.0"
READ = "document.getElementById('readings').textContent"
#: What a session that declares a region reads by right and the build of the bare language does not.
IDENTITY = ("navigator.language", "navigator.languages", "Intl locale")

source = (HERE / "texts_test.py").read_text(encoding="utf-8")
source = source[source.index('PAGE = """<!doctype'):source.index("@pytest.fixture")]
page_of_test = {"struct": struct, "zlib": zlib, "http": http, "List": List, "__name__": "texts"}
exec(compile(source, "texts_test.py", "exec"), page_of_test)


def ours(url, locale, extra_prefs):
    extra = {"locale": locale}
    if extra_prefs:
        extra["extra_prefs"] = extra_prefs
    with launch_case(os.environ["FF_ENGINE"], CASE, **extra) as browser:
        page = browser.new_page()
        page.goto(url)
        page.wait_for_function(READ, timeout=DEADLINE_S * 1000)
        return json.loads(page.evaluate(READ))


#: A CJK text without `lang`: which font the fallback takes (the advance is 1 em in every font, the ink box and the line are not).
HAN = """() => { const c = document.createElement('canvas').getContext('2d'); c.font = '64px sans-serif';
  const m = c.measureText('\u76f4\u6b21\u89d2\u9aa8'); const s = document.createElement('span'); s.textContent = '\u76f4\u6b21\u89d2\u9aa8';
  s.style.fontSize = '64px'; document.body.appendChild(s); const h = s.getBoundingClientRect().height; s.remove();
  return [m.width, m.actualBoundingBoxAscent, m.actualBoundingBoxDescent, h]; }"""


def of_a_context(url, session, context):
    """The readings in a context with a language of its own (None: the context takes the session's)."""
    with launch_case(os.environ["FF_ENGINE"], CASE, locale=session) as browser:
        ctx = browser.new_context(**({"locale": context} if context else {}))
        page = ctx.new_page()
        sent = []
        page.on("request", lambda request: sent.append(request.all_headers().get("accept-language")))
        page.goto(url)
        page.wait_for_function(READ, timeout=DEADLINE_S * 1000)
        got = json.loads(page.evaluate(READ))
        got["Accept-Language"] = sent[0] if sent else None
        got["han without lang"] = page.evaluate(HAN)
        return got


def contexts(url, arm):
    cases = [("session-en-context-none", "en-US", None, None), ("session-en-context-de", "en-US", "de-DE", "de"),
             ("session-en-context-ja", "en-US", "ja-JP", "ja"), ("session-ja-context-none", "ja-JP", None, "ja"),
             ("session-de-context-none", "de-DE", None, "de"), ("session-de-context-en", "de-DE", "en-US", None)]
    out = {}
    for name, session, context, record in cases:
        try:
            got = of_a_context(url, session, context)
        except Exception as error:  # the other cases are still worth reading
            print("READING", arm, name, "FAILED", ascii(str(error))[:600])
            continue
        out[name] = {"ours": got}
        print("READING", arm, name, "languages=%s intl=%s header=%s" % (got.get("navigator.languages"), got.get("Intl locale"), got.get("Accept-Language")),
              "switch=%s han=%s required=%s" % (got.get("svg switch"), got.get("han without lang"), ascii(got.get("validationMessage required"))))
        if record:
            retail = json.loads((HERE / ("retail_%s.json" % record)).read_text(encoding="utf-8"))["reading"]
            differing = [k for k in sorted(retail) if k not in IDENTITY and retail.get(k) != got.get(k)]
            out[name]["differing from retail " + record] = {k: [retail.get(k), got.get(k)] for k in differing}
            print("READING", arm, name, "against retail %s: differ=%d" % (record, len(differing)), "; ".join(differing)[:900])
    return out


def main(arm):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), page_of_test["_Site"])
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/" % server.server_port
    if arm == "context":
        out = contexts(url, arm)
        server.shutdown()
        with open("readings-%s.json" % arm, "w", encoding="utf-8") as fh:
            json.dump(out, fh, ensure_ascii=False, indent=1)
        return
    cases = [(lang, lang, lang, None) for lang in ("de", "ja", "ar", "pt-BR", "zh-CN")]
    cases += [("de-DE", "de-DE", "de", None), ("ja-JP", "ja-JP", "ja", None),
              ("de-DE-pref-as-published", "de-DE", "de", {"intl.locale.requested": "de-DE"}),
              ("ja-JP-pref-as-published", "ja-JP", "ja", {"intl.locale.requested": "ja-JP"})]
    out = {}
    for name, locale, record, extra_prefs in cases:
        retail = json.loads((HERE / ("retail_%s.json" % record)).read_text(encoding="utf-8"))["reading"]
        try:
            got = ours(url, locale, extra_prefs)
        except Exception as error:  # the other cases are still worth reading
            print("READING", arm, name, "FAILED", ascii(str(error))[:600])
            continue
        compared = [k for k in sorted(set(retail) | set(got)) if locale == record or k not in IDENTITY]
        differing = {k: [retail.get(k), got.get(k)] for k in compared if retail.get(k) != got.get(k)}
        out[name] = {"ours": got, "differing": differing}
        print("READING", arm, name, "read=%d compared=%d differ=%d" % (len(got), len(compared), len(differing)),
              "languages=%s intl=%s" % (got.get("navigator.languages"), got.get("Intl locale")),
              "required=%s" % ascii(got.get("validationMessage required")))
        for key, (theirs, mine) in list(differing.items())[:8]:
            print("DIFFERS", arm, name, key, "retail", ascii(theirs)[:160], "ours", ascii(mine)[:160])
    server.shutdown()
    with open("readings-%s.json" % arm, "w", encoding="utf-8") as fh:
        json.dump(out, fh, ensure_ascii=False, indent=1)


main(sys.argv[1])
