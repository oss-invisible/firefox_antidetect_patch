#!/usr/bin/env python3
"""The cases of scripts/ci/next_release.py (port-09). No network: the answer of `git ls-remote` is injected.

    python3 scripts/ci/test_next_release.py
"""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
BASE = "FIREFOX_162_0_2_RELEASE"
OLDER = ("FIREFOX_159_0_RELEASE", "FIREFOX_162_0_RELEASE", BASE)
NOT_RELEASES = ("FIREFOX_163_0b1_RELEASE", "FIREFOX_170_0esr_RELEASE", "FIREFOX_163_0_BUILD1")


def answer(*tags: str) -> str:
    return "".join("%040x\trefs/tags/%s\n" % (n, tag) for n, tag in enumerate(tags, start=1))


def said_for(listed, summary: str | None = None) -> tuple:
    """(exit, lines) of a run against a series on BASE; `listed` is the answer of ls-remote, or the exception it raises."""
    import next_release
    with tempfile.TemporaryDirectory() as made:
        series = Path(made)
        (series / "tools").mkdir()
        (series / "UPSTREAM.json").write_text(json.dumps({"mozilla_tag": BASE, "mozilla_repository": "https://example.invalid/firefox"}), encoding="utf-8")
        (series / "tools" / "next-tag.json").write_text(json.dumps({"tag": BASE, "checked_on": "2026-12-26"}), encoding="utf-8")

        def ls_remote(repository):
            if isinstance(listed, BaseException):
                raise listed
            return listed

        lines: list = []
        return next_release.run(series, ls_remote=ls_remote, say=lines.append, summary=summary), lines


def warns(listed, *words: str) -> bool:
    code, lines = said_for(listed)
    return code == 0 and len(lines) == 1 and lines[0].startswith("::warning ") and all(word in lines[0] for word in words)


def cases() -> list:
    out = []
    code, lines = said_for(answer(*OLDER))
    out.append(("next_release: with the base the newest release there is no warning, and the day of the file is said",
                code == 0 and len(lines) == 1 and "::warning" not in lines[0] and "2026-12-26" in lines[0]))
    code, lines = said_for(answer(*OLDER, *NOT_RELEASES))
    out.append(("next_release: a beta, an ESR and a build tag are not releases", code == 0 and "::warning" not in lines[0]))
    out.append(("next_release: a newer major release is warned about by name", warns(answer(*OLDER, "FIREFOX_163_0_RELEASE"), "FIREFOX_163_0_RELEASE")))
    out.append(("next_release: a newer patch release of the same major is warned about", warns(answer(*OLDER, "FIREFOX_162_0_3_RELEASE"), "FIREFOX_162_0_3_RELEASE")))
    out.append(("next_release: tags that cannot be read are a warning, not a silence",
                warns(subprocess.CalledProcessError(128, ["git", "ls-remote"]), "could not be read", BASE)))
    out.append(("next_release: an answer without the base is a warning, not a pass", warns(answer("FIREFOX_159_0_RELEASE"), "do not hold the base")))
    with tempfile.TemporaryDirectory() as made:
        summary = Path(made) / "summary.md"
        said_for(answer(*OLDER, "FIREFOX_163_0_RELEASE"), str(summary))
        out.append(("next_release: the warning is written in the summary of the run", summary.is_file() and "FIREFOX_163_0_RELEASE" in summary.read_text(encoding="utf-8")))
    workflow = (HERE.parents[1] / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
    out.append(("next_release: the job plan of release.yml runs it", "platform/ci/src/scripts/ci/next_release.py --series .series" in workflow))
    return out


def main() -> int:
    failures = 0
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
        failures += not ok
    print("%d/%d cases as expected" % (len(found) - failures, len(found)))
    return 1 if failures else 0


def test_next_release():
    bad = [name for name, ok in cases() if not ok]
    assert not bad, bad


if __name__ == "__main__":
    sys.exit(main())
