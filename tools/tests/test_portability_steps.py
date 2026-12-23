"""port-07, port-09, mirror-01: the steps that keep the series portable stay in checks.yml, unconditioned, and `engine.py check` reads the copies."""
import copy
import inspect

import pytest
import yaml

import engine
from engine import ROOT

WORKFLOW = ROOT / ".github" / "workflows" / "checks.yml"
CANDIDATE = "contains(github.workflow_ref, '/release.yml@')"
# (job, command, the condition the step has)
STEPS = [("rules", "python tools/engine.py deferred", CANDIDATE),
         ("rules", "python tools/engine.py check", None),
         ("port-dry", "python tools/engine.py port-dry", None)]


def _doc():
    return yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))


def _steps(doc, job, command):
    return [s for s in doc["jobs"].get(job, {}).get("steps", []) if str(s.get("run", "")).strip().startswith(command)
            and str(s.get("run", "")).strip()[len(command):][:1] in ("", " ")]


def problems(doc) -> list:
    out = []
    for name, command, condition in STEPS:
        job, found = doc["jobs"].get(name, {}), _steps(doc, name, command)
        if len(found) != 1:
            out.append("%s: not one step runs `%s`" % (name, command))
            continue
        if found[0].get("if") != condition or "if" in job:
            out.append("%s: `%s` has another condition" % (name, command))
        if found[0].get("continue-on-error") or job.get("continue-on-error"):
            out.append("%s: `%s` can fail and pass" % (name, command))
        if "--write" in found[0]["run"]:
            out.append("%s: `%s` writes the list it has to compare" % (name, command))
    return out


def test_the_portability_steps_are_in_the_workflow():
    assert problems(_doc()) == []


@pytest.mark.parametrize("name, command, condition", STEPS)
def test_a_step_taken_out_skipped_or_passed_is_red(name, command, condition):
    for change in (lambda job, step: job["steps"].remove(step), lambda job, step: step.__setitem__("if", "false"),
                   lambda job, step: step.__setitem__("continue-on-error", True)):
        doc = copy.deepcopy(_doc())
        change(doc["jobs"][name], _steps(doc, name, command)[0])
        assert len(problems(doc)) == 1 and command in problems(doc)[0]


def _check_reads_the_copies(source: str) -> bool:
    return "copies.undeclared(ROOT, series_folders())" in source


def test_engine_check_reads_the_copies():
    source = inspect.getsource(engine.check)
    assert _check_reads_the_copies(source)
    assert not _check_reads_the_copies(source.replace("copies.undeclared", "nothing"))
