#!/usr/bin/env python3
"""The parts of a suite (scripts/ci/suite_parts.py): the split loses nothing, and the join is red when a part is missing or ran something else."""
from __future__ import annotations

import json
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

from suite_parts import join, record, split


def cases() -> list:
    args = ["-m", "e2e", "tests/a.py", "tests/b.py::one", "tests/c.py", "tests/b.py::two"]
    one, two = split(args, "1/2"), split(args, "2/2")
    out = [
        ("the marker stays in every part", one[:2] == two[:2] == ["-m", "e2e"]),
        ("every test is in one part and no other", sorted(one[2:] + two[2:]) == sorted(args[2:]) and not set(one[2:]) & set(two[2:])),
        ("the node ids of one file stay together", [t for t in two if "b.py" in t] == ["tests/b.py::one", "tests/b.py::two"]),
    ]
    try:
        split(["tests/a.py"], "2/2")
        out.append(("a part with nothing to run is refused", False))
    except ValueError:
        out.append(("a part with nothing to run is refused", True))

    def lab(tmp: Path, changes: dict) -> list:
        for i in (1, 2):
            leg = tmp / ("leg%d" % i)
            leg.mkdir(parents=True)
            got = dict({"commit": "c", "engine": "e", "database": "d", "test": "t%d" % i, "drop": False}, **(changes if i == 2 else {}))
            if got["drop"]:
                continue
            (tmp / "ff").write_text(got["engine"], encoding="utf-8")
            (tmp / "seal").write_text("{}", encoding="utf-8")
            (tmp / "geo").write_text(json.dumps({"sha256": got["database"], "env": "x", "exists": True}), encoding="utf-8")
            record(leg / "part", "%d/2" % i, got["commit"], tmp / "ff", tmp / "seal", tmp / "geo")
            (leg / "j.xml").write_text('<testsuites><testsuite><testcase classname="m" name="%s"/></testsuite></testsuites>' % got["test"], encoding="utf-8")
        problems, folder = join(tmp, 2, "j.xml", tmp / "out" / "j.xml")
        if not problems and len(list(ET.parse(tmp / "out" / "j.xml").getroot().iter("testcase"))) != 2:
            return ["the joined junit does not have the tests of both parts"]
        return problems

    for title, changes, green in (("two parts that ran the same thing are joined", {}, True), ("a missing part is red", {"drop": True}, False),
                                  ("a part of another commit is red", {"commit": "z"}, False), ("a part with another engine is red", {"engine": "z"}, False),
                                  ("a part with another database is red", {"database": "z"}, False), ("a test that two parts ran is red", {"test": "t1"}, False)):
        with tempfile.TemporaryDirectory() as tmp:
            out.append((title, bool(lab(Path(tmp), changes)) != green))
    return out


def test_the_parts_of_a_suite():
    bad = [name for name, ok in cases() if not ok]
    assert not bad, bad


def main() -> int:
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
    return 0 if all(ok for _, ok in found) else 1


if __name__ == "__main__":
    sys.exit(main())
