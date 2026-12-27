#!/usr/bin/env python3
"""The verdict of the profile's reach, on the reports the legs left (the job `profile-use` of release.yml).

Each build leg holds its own build to Mozilla's with profile_use.py, after its uploads, and writes profile-use-<leg>.json. That step cannot
fail the build job: the gate and the gtests judge the same binaries and need it green, so a red there would lose the whole run for one line to
explain. The error is carried here:

  red    a leg of the plan's matrix has no report, or one that does not read as that leg's, or one that says something is wrong
  green  every leg of the matrix left a report that judged the build and found nothing wrong

    python3 profile_use_verdict.py --reports DIR --matrix JSON

DIR holds the reports (download-artifact with a pattern and merge-multiple). JSON is the plan's matrix, {"include": [{"leg": ...}, ...]}.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


def problems(reports: Path, leg: str) -> list:
    """What is wrong for `leg`, from its report in `reports`; [] when the report judged the build and found nothing."""
    name = "profile-use-%s.json" % leg
    try:
        report = json.loads((reports / name).read_text(encoding="utf-8"))
        of, wrong, said = report["leg"], report["wrong"], report["report"]
    except FileNotFoundError:
        return ["no report (%s): the build did not get to its profile step, or the upload failed" % name]
    except (OSError, ValueError, KeyError, TypeError) as exc:
        return ["%s does not read as a report: %s: %s" % (name, type(exc).__name__, exc)]
    if of != leg or not isinstance(wrong, list) or not isinstance(said, list):
        return ["%s is not the report of the leg %s" % (name, leg)]
    if not wrong and not said:
        return ["%s judged nothing: it has no line of report" % name]
    return [str(line) for line in wrong]


def main(argv) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--reports", required=True, type=Path)
    ap.add_argument("--matrix", required=True)
    a = ap.parse_args(argv)
    legs = [row["leg"] for row in json.loads(a.matrix).get("include", [])]
    if not legs:
        print("::error::profile-use: the plan's matrix names no leg", flush=True)
        return 1
    red = False
    for leg in legs:
        wrong = problems(a.reports, leg)
        for line in wrong:
            print("::error::profile-use (%s): %s" % (leg, line), flush=True)
        if not wrong:
            print("profile-use (%s): the profile reaches what it reaches in Mozilla's build, or a file of the series explains it" % leg, flush=True)
        red = red or bool(wrong)
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
