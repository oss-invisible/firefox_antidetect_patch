# Probe, never merged: what the Japanese retail reads under the Windows formats of three countries (the source of "a format of another language is not used").
import json
import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path("wrapper/tests").resolve()))

import test_the_texts_of_a_page_are_those_of_the_localized_retail_e2e as texts  # noqa: E402
from _servers import LocalServer  # noqa: E402
from _windows_culture import windows_regional_format  # noqa: E402

out = {}
with LocalServer(("0.0.0.0", 0), texts._Site) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = "http://127.0.0.1:%d/formats" % server.server_port
    try:
        for culture in ("it-IT", "ja-JP", "en-US"):
            with windows_regional_format(culture):
                out["ja build under " + culture] = texts._retail_reads(texts.localized_executable("ja"), url, prefs=texts.POPUP_PREFS)["page"]
    finally:
        server.shutdown()
Path("readings-ja-under.json").write_text(json.dumps(out, ensure_ascii=False, indent=1), encoding="utf-8")
print(json.dumps({name: [r.get("DateTimeFormat locale"), r.get("toLocaleString"), r.get("number")] for name, r in out.items()}, ensure_ascii=True))
