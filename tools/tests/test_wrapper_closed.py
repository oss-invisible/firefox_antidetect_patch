"""A defect closed by a test of the wrapper stays closed only while that test is registered and passed in the run, one closed by a test of the MCP server or of the
core only while that test is registered there, and a row withdrawn stands only while its test passed on both systems (tools/wrapper_closed.py).

    python -m pytest -q tools/tests/test_wrapper_closed.py
"""
import json
import re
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
OTHERS = sorted(wrapper_closed.OTHERS)


def other_row(prefix):
    return {**ROW, "id": "F2", "closed_by": f"{prefix}:{TEST}"}


def run_other(tmp_path, prefix, registry, rows=None, given=True):
    """`registry` is the text of that repository's ci/regressions.json, None for no file; `given` is whether its option is passed."""
    (tmp_path / "open-defects.json").write_text(json.dumps([other_row(prefix)] if rows is None else rows), encoding="utf-8")
    for folder in ("wrapper", prefix):
        (tmp_path / folder / "ci").mkdir(parents=True)
    (tmp_path / "wrapper" / "ci" / "regressions.json").write_text("[]", encoding="utf-8")
    if registry is not None:
        (tmp_path / prefix / "ci" / "regressions.json").write_text(registry, encoding="utf-8")
    (tmp_path / "results").mkdir()
    option = [f"--{prefix}", str(tmp_path / prefix)] if given else []
    return wrapper_closed.main(["--file", str(tmp_path / "open-defects.json"), "--wrapper", str(tmp_path / "wrapper"), "--results", str(tmp_path / "results"), *option])


@pytest.mark.parametrize("prefix", OTHERS)
def test_a_test_registered_in_its_repository_closes_the_row(tmp_path, prefix):
    assert run_other(tmp_path, prefix, json.dumps([{"test": TEST}])) == 0


@pytest.mark.parametrize("prefix", OTHERS)
@pytest.mark.parametrize("registry", [[], [{"test": TEST + "_more"}], [{"test": "tests/test_b.py::test_one"}]])
def test_a_test_its_repository_does_not_register_closes_nothing(tmp_path, registry, prefix, capsys):
    assert run_other(tmp_path, prefix, json.dumps(registry)) == 1
    assert "row F2" in capsys.readouterr().out


@pytest.mark.parametrize("prefix", OTHERS)
@pytest.mark.parametrize("registry,given", [(None, True), ("[", True), ('[{"name": "x"}]', True), (json.dumps([{"test": TEST}]), False)])
def test_a_registry_that_cannot_be_read_is_red_with_its_reason(tmp_path, registry, given, prefix, capsys):
    assert run_other(tmp_path, prefix, registry, given=given) == 1
    out = capsys.readouterr().out
    assert out.startswith("RED") and "regressions.json" in out


@pytest.mark.parametrize("prefix", OTHERS)
def test_without_a_row_closed_in_a_repository_its_registry_is_not_needed(tmp_path, prefix):
    assert run_other(tmp_path, prefix, None, rows=[], given=False) == 0


def test_the_registry_of_one_repository_does_not_close_a_row_of_the_other(tmp_path):
    assert run_other(tmp_path, "mcp", json.dumps([{"test": TEST}]), rows=[other_row("core")]) == 1


WITHDRAWN_ROW = {"id": "F3", "area": "network", "since": "2026-12-24",
                 "withdrawn": {"date": "2026-12-26", "reason": "not reproduced", "run": "oss-invisible/playwright/actions/runs/1", "test": "wrapper:" + TEST}}


def test_a_withdrawn_row_stands_on_its_test_passed_on_each_system_with_no_registry_row(tmp_path):
    assert run(tmp_path, [PASSED], [PASSED], rows=(WITHDRAWN_ROW,), registry=()) == 0


@pytest.mark.parametrize("linux,windows", [([], [PASSED]), ([PASSED], []), ([CASE.format(name="test_one", body="<skipped/>")], [PASSED]),
                                           ([PASSED], [CASE.format(name="test_one", body="<failure/>")]), ([CASE.format(name="test_one_more", body="")], [PASSED])])
def test_a_withdrawn_row_whose_test_did_not_pass_on_a_system_is_red(tmp_path, linux, windows, capsys):
    assert run(tmp_path, linux, windows, rows=(WITHDRAWN_ROW,), registry=()) == 1
    assert "row F3" in capsys.readouterr().out


def test_a_withdrawn_row_on_a_test_of_another_repository_is_red(tmp_path):
    row = {**WITHDRAWN_ROW, "withdrawn": {**WITHDRAWN_ROW["withdrawn"], "test": "mcp:" + TEST}}
    assert run(tmp_path, [PASSED], [PASSED], rows=(row,), registry=()) == 1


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


# A row withdrawn "as retail" names no test: it stands on the list of the wrapper's main (--package).
RUN = "oss-invisible/playwright/actions/runs/1"
COUNTS = [{"times": 11, "of": 50000, "run": RUN}, {"times": 7, "of": 720, "run": "oss-invisible/playwright/actions/runs/2"}]
ENTRY_D = {"id": "D84", "counted": {"leaf": "a script listed twice", "retail": COUNTS}}
COUNTED_ROW = {"id": "F4", "area": "automation", "since": "2026-12-24", "withdrawn": {"date": "2026-12-26", "reason": "as retail", "run": RUN, "mozilla": "D84"}}


def run_package(tmp_path, rows, entries=(ENTRY_D,), given=True, listed=True):
    package = tmp_path / "package"
    (package / "ci").mkdir(parents=True)
    if listed:
        (package / "ci" / "mozilla-defects.json").write_text(json.dumps(list(entries)), encoding="utf-8")
    (tmp_path / "open-defects.json").write_text(json.dumps(list(rows)), encoding="utf-8")
    (tmp_path / "wrapper" / "ci").mkdir(parents=True)
    (tmp_path / "wrapper" / "ci" / "regressions.json").write_text("[]", encoding="utf-8")
    (tmp_path / "results").mkdir()
    option = ["--package", str(package)] if given else []
    return wrapper_closed.main(["--file", str(tmp_path / "open-defects.json"), "--wrapper", str(tmp_path / "wrapper"), "--results", str(tmp_path / "results"), *option])


def test_a_row_withdrawn_as_retail_stands_on_the_counts_with_no_test(tmp_path, capsys):
    assert run_package(tmp_path, [COUNTED_ROW]) == 0
    assert "1 withdrawn" in capsys.readouterr().out


def test_a_row_withdrawn_as_retail_without_the_list_of_the_wrapper_is_red(tmp_path, capsys):
    assert run_package(tmp_path, [COUNTED_ROW], given=False) == 1
    assert "were not given" in capsys.readouterr().out


@pytest.mark.parametrize("entries,said", [
    ([], "D84 is not an entry"),
    ([{**ENTRY_D, "id": "D83"}], "D84 is not an entry"),
    ([{"id": "D84", "signature": {}}], "holds no counts of retail"),
    ([{"id": "D84", "counted": {"leaf": "x", "retail": []}}], "holds no counts of retail"),
    ([{"id": "D84", "counted": {"leaf": "x", "retail": [{"times": 0, "of": 720, "run": RUN}]}}], "holds no counts of retail"),
    ([{"id": "D84", "counted": {"leaf": "x", "retail": [{"times": 8, "of": 7, "run": RUN}]}}], "holds no counts of retail"),
    ([{"id": "D84", "counted": {"leaf": "x", "retail": [{"times": 1, "of": 7}]}}], "holds no counts of retail"),
    ([{"id": "D84", "counted": {"leaf": "x", "retail": [{"times": "1", "of": 7, "run": RUN}]}}], "holds no counts of retail"),
    ([{"id": "D84", "counted": {"leaf": "x", "retail": [{"times": 1, "of": 7, "run": RUN + "9"}]}}], "none of the runs of the counts of D84"),
])
def test_a_counted_row_without_retails_counts_is_red(tmp_path, entries, said, capsys):
    assert run_package(tmp_path, [COUNTED_ROW], entries=entries) == 1
    out = capsys.readouterr().out
    assert "row F4" in out and said in out


def test_a_missing_list_of_the_wrapper_is_red(tmp_path, capsys):
    assert run_package(tmp_path, [COUNTED_ROW], listed=False) == 1
    assert capsys.readouterr().out.startswith("RED")


def job_of(name):
    """The lines of one job of release.yml, without the comments."""
    lines = (TOOLS.parent / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8").splitlines()
    start = lines.index(f"  {name}:") + 1
    end = next((n for n in range(start, len(lines)) if re.match(r"  [\w-]", lines[n])), len(lines))
    return "\n".join(line for line in lines[start:end] if not line.lstrip().startswith("#"))


def test_the_job_checks_out_the_series_and_reads_the_wrapper_as_data():
    """A checkout of another repository's ref followed by a step is the shape of a poisoned cache (CodeQL actions/cache-poisoning/poisonable-step)."""
    job = job_of("wrapper-closed")
    checkouts = job.count("uses: actions/checkout@")
    assert checkouts == 1 and "repository:" not in job, "wrapper-closed checks out the series and nothing else; the wrapper's file is read through the API"
    assert not re.search(r"git (clone|fetch|checkout|pull)|gh (repo clone|pr checkout)", job), "no other road brings a tree of another repository"
    assert job.count("persist-credentials: false") == checkouts, "no token stays on the disk of the job"
    assert "WRAPPER_COMMIT: ${{ needs.plan.outputs.wrapper_commit }}" in job and "contents/ci/regressions.json?ref=$WRAPPER_COMMIT" in job, \
        "the registry read is the one of the wrapper's commit of the plan"



def test_the_job_reads_the_list_of_mozilla_defects_of_the_wrappers_commit_and_hands_it_over():
    """A row withdrawn "as retail" is red without --package, and the list it is read on is the one of the commit the run takes."""
    job = job_of("wrapper-closed")
    assert 'contents/ci/mozilla-defects.json?ref=$WRAPPER_COMMIT" > .wrapper/ci/mozilla-defects.json' in job
    assert "--package .wrapper" in job
