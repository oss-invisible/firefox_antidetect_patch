"""A defect closed by a test of the wrapper stays closed only while that test is registered and passed in the run (tools/wrapper_closed.py).

    python -m pytest -q tools/tests/test_wrapper_closed.py
"""
import json
import sys
from pathlib import Path

import pytest

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import wrapper_closed  # noqa: E402

TEST = "tests/test_a.py::test_one"
ROW = {"id": "F1", "area": "network", "since": "2026-12-24", "closed_by": "wrapper:" + TEST}
ENTRY = {"test": TEST, "os": ["linux", "windows"]}
CASE = '<testcase classname="tests.test_a" name="{name}">{body}</testcase>'


def run(tmp_path, linux, windows, rows=(ROW,), registry=(ENTRY,)):
    (tmp_path / "open-defects.json").write_text(json.dumps(list(rows)), encoding="utf-8")
    (tmp_path / "wrapper" / "ci").mkdir(parents=True)
    (tmp_path / "wrapper" / "ci" / "regressions.json").write_text(json.dumps(list(registry)), encoding="utf-8")
    for system, cases in (("linux", linux), ("windows", windows)):
        folder = tmp_path / "results" / f"result-wrapper.e2e-{system}"
        folder.mkdir(parents=True)
        (folder / "junit.xml").write_text("<testsuite>" + "".join(cases) + "</testsuite>", encoding="utf-8")
    return wrapper_closed.main(["--file", str(tmp_path / "open-defects.json"), "--wrapper", str(tmp_path / "wrapper"), "--results", str(tmp_path / "results")])


PASSED = CASE.format(name="test_one", body="")


def test_a_registered_test_that_passed_on_each_system_closes_the_row(tmp_path):
    assert run(tmp_path, [PASSED], [PASSED]) == 0


def test_a_file_named_alone_takes_every_row_of_the_file(tmp_path):
    rows = [{**ROW, "closed_by": "wrapper:tests/test_a.py"}]
    assert run(tmp_path, [PASSED], [PASSED], rows=rows) == 0


@pytest.mark.parametrize("linux", [[], [CASE.format(name="test_one", body="<skipped/>")], [CASE.format(name="test_one", body="<failure/>")],
                                   [PASSED, CASE.format(name="test_one[b]", body="<error/>")], [CASE.format(name="test_one_more", body="")]])
def test_a_test_that_did_not_pass_leaves_the_row_open(tmp_path, linux):
    assert run(tmp_path, linux, [PASSED]) == 1


def test_a_test_the_wrapper_does_not_register_closes_nothing(tmp_path):
    assert run(tmp_path, [PASSED], [PASSED], registry=[]) == 1


def test_no_results_at_all_is_red(tmp_path):
    (tmp_path / "open-defects.json").write_text(json.dumps([ROW]), encoding="utf-8")
    (tmp_path / "ci").mkdir()
    (tmp_path / "ci" / "regressions.json").write_text(json.dumps([ENTRY]), encoding="utf-8")
    (tmp_path / "results").mkdir()
    assert wrapper_closed.main(["--file", str(tmp_path / "open-defects.json"), "--wrapper", str(tmp_path), "--results", str(tmp_path / "results")]) == 1
