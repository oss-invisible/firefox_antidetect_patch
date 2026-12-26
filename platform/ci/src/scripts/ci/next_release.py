#!/usr/bin/env python3
"""port-09: is there a Mozilla release newer than the base of the series? The job `plan` of release.yml asks, on every candidate and release.

`port-dry` reads only tools/next-tag.json, so that a commit keeps its verdict. This is where the tags of Mozilla are read in the network: while the base
is the newest release the file pins the base and says on which day (`checked_on`), and nobody would know when that stops being true. It warns and never
fails a run: the pin moves in a change of the series.

    python3 scripts/ci/next_release.py --series <dir of the series>
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import git_network

#: A release tag, digits only: never a beta (FIREFOX_163_0b1_RELEASE), never an ESR (docs/UPDATE.md, "Choose the tag").
RELEASE = re.compile(r"refs/tags/(FIREFOX_\d+(?:_\d+)*_RELEASE)$", re.MULTILINE)


def number(tag: str) -> tuple:
    """(162, 0, 2) of FIREFOX_162_0_2_RELEASE."""
    return tuple(int(part) for part in tag[len("FIREFOX_"):-len("_RELEASE")].split("_"))


def git_ls_remote(repository: str) -> str:
    return git_network.run(["git", "ls-remote", "--tags", "--refs", repository, "refs/tags/FIREFOX_*_RELEASE"], capture_output=True, text=True).stdout


def warning(title: str, text: str, say, summary: str | None) -> None:
    say("::warning title=%s::%s" % (title, text))
    if summary:
        with open(summary, "a", encoding="utf-8") as out:
            out.write("> [!WARNING]\n> %s\n" % text)


def run(series: Path, *, ls_remote=git_ls_remote, say=print, summary: str | None = None) -> int:
    upstream = json.loads((series / "UPSTREAM.json").read_text(encoding="utf-8"))
    pinned = json.loads((series / "tools" / "next-tag.json").read_text(encoding="utf-8"))
    base = upstream["mozilla_tag"]
    try:
        listed = RELEASE.findall(ls_remote(upstream["mozilla_repository"]))
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        warning("Mozilla releases not read", "the tags of %s could not be read (%s): whether a release follows %s is not known"
                % (upstream["mozilla_repository"], exc, base), say, summary)
        return 0
    if base not in listed:
        warning("Mozilla releases not read", "the tags read from %s do not hold the base %s: whether a release follows it is not known"
                % (upstream["mozilla_repository"], base), say, summary)
        return 0
    newer = sorted((tag for tag in listed if number(tag) > number(base)), key=number)
    if newer:
        warning("A Firefox release newer than the base", "Mozilla has published %s, newer than %s, the base of the series: pin it in tools/next-tag.json (port-09)"
                % (", ".join(newer), base), say, summary)
    else:
        say("no Mozilla release after %s (tools/next-tag.json pins %s, checked on %s)" % (base, pinned["tag"], pinned.get("checked_on", "no day")))
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--series", type=Path, required=True)
    args = parser.parse_args(argv)
    return run(args.series, summary=os.environ.get("GITHUB_STEP_SUMMARY"))


if __name__ == "__main__":
    sys.exit(main())
