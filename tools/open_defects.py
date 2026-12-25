"""The defects the series knows of and has not closed: while one is open, no release is made (tools/open-defects.json).

The job `open-defects` of checks.yml, the plan of release.yml (before any build) and publish.yml (before the release is made) run this on the list of main. The file is public, so a row says no more than the area of the defect
(one of AREAS), never what a site can read: the words stay private until the defect is closed, and are then those of its row in tools/regressions.json.
A row closed by a test of the series is closed only in the change that adds that test to tools/regressions.json.
Every row of main stays in the file (tools/tests/test_open_defects.py), in one of three states: open (no further field) stops a
release; closed_by names the test that closes it, a row of tools/regressions.json or, with the prefix `wrapper:`, a test of the wrapper; accepted says who decided to
leave a known defect out and when, and the plan prints it every time. A candidate and a red-on-old run print the same and go on. A file that is missing or wrong is
red for every kind, and no option skips the check.

    python tools/open_defects.py --file tools/open-defects.json --regressions tools/regressions.json --kind release
"""
import argparse
import datetime
import json
import re
import sys
from pathlib import Path

KINDS = ("release", "candidate", "red-on-old")
NEEDED = ("id", "area", "since")
AREAS = ("network", "input", "navigation", "graphics", "fonts", "storage", "automation")
ID = re.compile(r"[A-Z]+\d+(/[A-Z]+\d+)*")
STATES = ("closed_by", "accepted")
# The one reason the public file gives, with the release that leaves the defect in: the file says no more about a defect than its area.
ACCEPTED_REASON = "already in a published release, outside the goals of {release}"
WRAPPER_TEST = re.compile(r"wrapper:tests/[\w./-]+\.py(::[\w\[\]-]+)?")


def is_date(value):
    try:
        return isinstance(value, str) and datetime.date.fromisoformat(value).isoformat() == value
    except ValueError:
        return False


def problems(rows, registry):
    """What is wrong with the rows, one line each. `registry` is the set of the tests of tools/regressions.json."""
    if not isinstance(rows, list):
        return ["the file is not a JSON array of rows"]
    found, seen = [], set()
    for number, row in enumerate(rows, 1):
        if not isinstance(row, dict):
            found.append(f"row {number}: not an object")
            continue
        name = row.get("id") or f"row {number}"
        unknown = sorted(set(row) - set(NEEDED) - set(STATES))
        if unknown:
            found.append(f"{name}: unknown field {', '.join(unknown)}")
        for key in NEEDED:
            if not isinstance(row.get(key), str) or not row[key].strip():
                found.append(f"{name}: {key} is missing")
        if "id" in row and not (isinstance(row["id"], str) and ID.fullmatch(row["id"])):
            found.append(f"row {number}: id is a number such as F12, never words")
        if "area" in row and row["area"] not in AREAS:
            found.append(f"{name}: area is one of {', '.join(AREAS)}")
        if "since" in row and not is_date(row["since"]):
            found.append(f"{name}: since is not a date YYYY-MM-DD")
        if name in seen:
            found.append(f"{name}: twice in the file")
        seen.add(name)
        if all(key in row for key in STATES):
            found.append(f"{name}: both closed_by and accepted")
        if "closed_by" in row:
            test = row["closed_by"]
            if not isinstance(test, str) or not (test in registry or WRAPPER_TEST.fullmatch(test)):
                found.append(f"{name}: closed_by is neither a test of tools/regressions.json nor wrapper:tests/<file>.py")
        if "accepted" in row:
            said = row["accepted"]
            if not isinstance(said, dict) or set(said) != {"by", "date", "release", "reason"} or said["by"] != "the owner" or not is_date(said["date"]) or type(said["release"]) is not int or said["reason"] != ACCEPTED_REASON.format(release=said["release"]):
                found.append(f'{name}: accepted is {{"by": "the owner", "date": "YYYY-MM-DD", "release": N, "reason": "{ACCEPTED_REASON.format(release='N')}"}}')
    return found


def gone(rows, main_rows):
    """The ids of main's rows that `rows` no longer has: a row is closed or accepted, never deleted."""
    kept = {row.get("id") for row in rows if isinstance(row, dict)}
    return [row["id"] for row in main_rows if row["id"] not in kept]


def unproven(rows, main_rows, main_registry):
    """The ids of rows this change closes with a test main's registry already had: a row leaves only with the registry row of the test that proves it, added by the
    same change. A `wrapper:` test is registered in the wrapper, which this repository cannot read."""
    before = {row["id"] for row in main_rows if "closed_by" in row}
    return [row["id"] for row in rows if "closed_by" in row and row["id"] not in before and row["closed_by"] in main_registry]


def state(row):
    return "closed" if "closed_by" in row else "accepted" if "accepted" in row else "open"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--file", required=True)
    parser.add_argument("--regressions", required=True)
    parser.add_argument("--kind", required=True, choices=KINDS)
    options = parser.parse_args(argv)
    try:
        rows = json.loads(Path(options.file).read_text(encoding="utf-8"))
        registry = {row["test"] for row in json.loads(Path(options.regressions).read_text(encoding="utf-8"))}
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"RED: the known defects cannot be read: {error}")
        return 1
    wrong = problems(rows, registry)
    if wrong:
        print("RED: " + options.file + " is wrong:\n  " + "\n  ".join(wrong))
        return 1
    for row in rows:
        if state(row) == "accepted":
            print(f"accepted by the owner on {row['accepted']['date']}, left in this release: {row['id']} ({row['area']})")
    still = [row for row in rows if state(row) == "open"]
    for row in still:
        print(f"open since {row['since']}: {row['id']} ({row['area']})")
    if still and options.kind == "release":
        print(f"RED: {len(still)} known defects are open, and no release is made while one is")
        return 1
    print(f"ok: {len(rows)} rows, {len(still)} open ({options.kind})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
