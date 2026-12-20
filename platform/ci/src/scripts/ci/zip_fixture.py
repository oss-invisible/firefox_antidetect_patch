"""The zip archives of the tests that read published_gate.py's artifacts: `zipped(members)` is the bytes of an archive of {name: bytes}.

    zipped({"a.txt": b"x"})    -> the bytes of a zip with one member, a.txt
"""
from __future__ import annotations

import io
import zipfile


def zipped(members: dict) -> bytes:
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, data in members.items():
            z.writestr(name, data)
    return out.getvalue()
