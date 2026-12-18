"""Every suite starts by itself on every push of any branch, with or without a pull request: branch.yml calls the series' round, checks.yml,
on a push of a branch that is not main and has no open pull request with base main (series.yml's round already runs on that commit).

branch.yml is written by hand and only at the root (ROOT_ONLY_WORKFLOWS: the export neither copies nor deletes it). This test is red when it is missing, when it
runs on anything but a push of a branch other than main, when a newer push does not replace the older round, when the call of checks.yml is not behind the
route, or when the verdict does not wait for both. It is also red when a push of a -red-on-old branch (born before main's newest commits, so check against
origin/main is red by construction) is not ignored.

    python -m pytest tools/tests
"""
import re
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import export_paths  # noqa: E402

WORKFLOW = ROOT / ".github" / "workflows" / "branch.yml"


def _load():
    return yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))


def test_branch_yml_is_a_root_only_workflow():
    doc = _load()
    assert doc["name"] == "branch"
    assert "branch.yml" in export_paths.ROOT_ONLY_WORKFLOWS
    assert export_paths.kind(".github/workflows/branch.yml") == export_paths.OWN


def test_it_runs_on_a_push_of_any_branch_but_main_and_on_nothing_else():
    on = _load().get(True, _load().get("on"))   # PyYAML reads the key `on` as True
    assert set(on) == {"push"}, "a pull_request, tag or dispatch trigger changes who starts the round"
    push = on["push"]
    assert set(push) == {"branches-ignore"}, "branches or tags would narrow the push or add the tags"
    assert "main" in push["branches-ignore"] and "gh-readonly-queue/**" in push["branches-ignore"]


def test_a_newer_push_of_the_branch_replaces_the_older_round():
    concurrency = _load()["concurrency"]
    assert "github.ref" in concurrency["group"]
    assert concurrency["cancel-in-progress"] is True


def test_the_route_reads_pull_requests_and_the_checks_are_called_behind_it():
    jobs = _load()["jobs"]
    route = jobs["route"]
    assert route["permissions"]["pull-requests"] == "read"
    assert "run" in route["outputs"]
    call = jobs["checks"]
    assert call["uses"] == "./.github/workflows/checks.yml"
    assert call["needs"] == "route" or call["needs"] == ["route"]
    assert call["if"] == "needs.route.outputs.run == 'true'"
    assert "CLOSED_SOURCE_DEPLOY_KEY" in call["secrets"]


def test_the_one_verdict_waits_for_the_route_and_the_checks_and_always_runs():
    verdict = _load()["jobs"]["verdict"]
    assert verdict["needs"] == ["route", "checks"]
    assert verdict["if"] == "always()"


def _filter_regex(pattern):
    """GitHub's filter rules: ** matches any characters including /, * any characters but /."""
    out, i = [], 0
    while i < len(pattern):
        if pattern.startswith("**", i):
            out.append(".*")
            i += 2
        elif pattern[i] == "*":
            out.append("[^/]*")
            i += 1
        else:
            out.append(re.escape(pattern[i]))
            i += 1
    return re.compile("".join(out) + r"\Z")


def test_a_red_on_old_branch_starts_no_round():
    doc = _load()
    ignored = doc.get(True, doc.get("on"))["push"]["branches-ignore"]   # PyYAML reads the key `on` as True
    assert "**-red-on-old" in ignored, "a -red-on-old branch is born before main's newest commits: check against origin/main is red by construction"
    pattern = _filter_regex("**-red-on-old")
    assert pattern.match("latitude/e76-route-red-on-old")
    assert not pattern.match("latitude/e76-route")
    assert not pattern.match("ci/rounds-on-every-push")
