"""While the series knows of an open defect no release is made (tools/open-defects.json, tools/open_defects.py).

    python -m pytest -q tools/tests/test_open_defects.py
"""
import json
import re
import sys
from pathlib import Path

import pytest

TOOLS = Path(__file__).resolve().parents[1]
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import engine  # noqa: E402
import open_defects  # noqa: E402

OPEN = {"id": "F1", "area": "network", "since": "2026-12-24"}
ACCEPTED = {"by": "the owner", "date": "2026-12-24"}


def run(tmp_path, rows, kind, registry=({"test": "gtest:A.B"},), text=None):
    listed, known = tmp_path / "open-defects.json", tmp_path / "regressions.json"
    if rows is not None:
        listed.write_text(json.dumps(rows) if text is None else text, encoding="utf-8")
    known.write_text(json.dumps(list(registry)), encoding="utf-8")
    return open_defects.main(["--file", str(listed), "--regressions", str(known), "--kind", kind])


def test_an_empty_list_passes_a_release(tmp_path):
    assert run(tmp_path, [], "release") == 0


def test_an_open_row_stops_a_release_and_is_printed_by_a_candidate(tmp_path, capsys):
    assert run(tmp_path, [OPEN], "release") == 1
    assert run(tmp_path, [OPEN], "candidate") == 0
    assert run(tmp_path, [OPEN], "red-on-old") == 0
    assert capsys.readouterr().out.count("F1 (network)") == 3


@pytest.mark.parametrize("field", [{"closed_by": "gtest:A.B"}, {"closed_by": "wrapper:tests/test_x_e2e.py::test_y"}, {"accepted": ACCEPTED}])
def test_a_closed_or_accepted_row_passes_a_release(tmp_path, field):
    assert run(tmp_path, [{**OPEN, **field}], "release") == 0


def test_an_accepted_row_is_printed_every_time(tmp_path, capsys):
    run(tmp_path, [{**OPEN, "accepted": ACCEPTED}], "release")
    assert "accepted by the owner on 2026-12-24" in capsys.readouterr().out


@pytest.mark.parametrize("row", [
    {**OPEN, "closed_by": "gtest:A.Other"},
    {**OPEN, "closed_by": "tests/test_x_e2e.py"},
    {**OPEN, "closed_by": "gtest:A.B", "accepted": ACCEPTED},
    {**OPEN, "accepted": {"by": "the owner"}},
    {**OPEN, "accepted": {"by": "somebody", "date": "2026-12-24"}},
    {**OPEN, "since": "24/12"},
    {**OPEN, "closed": True},
    {**OPEN, "what": "a sentence"},
    {**OPEN, "area": "other"},
    {**OPEN, "id": "a sentence"},
    {key: value for key, value in OPEN.items() if key != "since"},
    {key: value for key, value in OPEN.items() if key != "area"},
])
@pytest.mark.parametrize("kind", open_defects.KINDS)
def test_a_wrong_row_is_red_for_every_kind(tmp_path, row, kind):
    assert run(tmp_path, [row], kind) == 1


@pytest.mark.parametrize("kind", open_defects.KINDS)
def test_a_missing_or_broken_file_is_red(tmp_path, kind):
    assert run(tmp_path, None, kind) == 1
    assert run(tmp_path, [], kind, text="[") == 1
    assert run(tmp_path, {}, kind) == 1


def test_a_kind_that_is_empty_is_red(tmp_path):
    with pytest.raises(SystemExit) as stop:
        run(tmp_path, [], "")
    assert stop.value.code == 2


def test_the_file_of_the_series_has_the_right_shape():
    registry = {row["test"] for row in json.loads((TOOLS / "regressions.json").read_text(encoding="utf-8"))}
    rows = json.loads((TOOLS / "open-defects.json").read_text(encoding="utf-8"))
    assert open_defects.problems(rows, registry) == []


def test_a_row_of_main_that_is_gone_is_found():
    main_rows = [OPEN, {**OPEN, "id": "F2"}]
    assert open_defects.gone([OPEN], main_rows) == ["F2"]
    assert open_defects.gone([{**OPEN, "accepted": ACCEPTED}, {**OPEN, "id": "F2", "closed_by": "gtest:A.B"}], main_rows) == []


def test_no_row_of_main_is_gone():
    """Main is read from git, as the budgets are; a main without the file is the first entry, a main that does not resolve is red."""
    assert engine.compare_ref_resolves(engine.compare_ref()), "origin/main does not resolve: fetch it"
    text = engine.main_budget_text("open-defects.json")
    rows = json.loads((TOOLS / "open-defects.json").read_text(encoding="utf-8"))
    assert open_defects.gone(rows, json.loads(text) if text is not None else []) == []


RELEASE_STEP = """name: The known defects of the series
env:
  KIND: ${{ steps.plan.outputs.kind }}
run: python3 .series/tools/open_defects.py --file .series/tools/open-defects.json --regressions .series/tools/regressions.json --kind "$KIND\""""

REPUBLISH_STEP = """name: The known defects of the series
env:
  SERIES_MAIN: ${{ needs.mains.outputs.series_main }}
run: |
  set -e
  python3 .series/platform/ci/src/scripts/ci/git_network.py git -C .series fetch --no-tags --depth=1 origin "$SERIES_MAIN"
  mkdir .main-list
  for f in open_defects.py open-defects.json regressions.json; do git -C .series show "$SERIES_MAIN:tools/$f" > ".main-list/$f"; done
  python3 .main-list/open_defects.py --file .main-list/open-defects.json --regressions .main-list/regressions.json --kind release"""


def step_without_comments(step):
    """The step as its keys and commands, at column 0: what a comment or a blank line adds is dropped."""
    lines = [line for line in step.splitlines() if line.strip() and not line.lstrip().startswith("#")]
    return "\n".join([lines[0].strip()] + [line[8:] for line in lines[1:]])


@pytest.mark.parametrize("workflow,expected", [("release.yml", RELEASE_STEP), ("republish.yml", REPUBLISH_STEP)])
def test_the_plan_of_each_workflow_that_makes_a_draft_runs_the_check_with_no_way_around_it(workflow, expected):
    """The step is compared whole: an `if`, a `continue-on-error`, a pipe or a `; true` anywhere in it is a difference. The job itself has no condition either."""
    text = (ROOT / ".github" / "workflows" / workflow).read_text(encoding="utf-8")
    plan = re.search(r"^  plan:\n(.*?)(?=^  [\w-]+:\n)", text, re.S | re.M).group(1)
    assert not re.search(r"^    (if|continue-on-error):", plan, re.M), f"{workflow}: the plan job has no condition"
    steps = [step for step in re.split(r"^      - ", plan, flags=re.M) if "open_defects.py" in step]
    assert len(steps) == 1, f"{workflow}: the plan job runs tools/open_defects.py in one step"
    assert step_without_comments(steps[0]) == expected
