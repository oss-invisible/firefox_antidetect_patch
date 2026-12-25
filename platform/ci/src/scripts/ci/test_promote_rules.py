#!/usr/bin/env python3
"""promote_rules.py: what GitHub will ask when the release tag is made is asked before the approval.

No network: `gh` is a double that answers as the API does."""
from __future__ import annotations

import sys
from pathlib import Path

import yaml

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import promote_rules as pr  # noqa: E402

WORKFLOWS = HERE.parents[1] / ".github" / "workflows"
REPO, SHA, ACTIONS = "o/engine", "a" * 40, 15368
NOREPLY = "1+x@users.noreply.github.com"


def ruleset(number: int, rules: list, include=("refs/tags/firefox-*",), enforcement="active") -> dict:
    return {"id": number, "name": "set %d" % number, "enforcement": enforcement, "conditions": {"ref_name": {"include": list(include), "exclude": []}}, "rules": rules}


def asks_checks(*contexts: str, on_create=True) -> dict:
    return {"type": "required_status_checks", "parameters": {"do_not_enforce_on_create": not on_create,
                                                            "required_status_checks": [{"context": c, "integration_id": ACTIONS} for c in contexts]}}


def asks_deployments(*environments: str) -> dict:
    return {"type": "required_deployments", "parameters": {"required_deployment_environments": list(environments)}}


def run(name: str, conclusion="SUCCESS", app=ACTIONS) -> dict:
    return {"__typename": "CheckRun", "name": name, "conclusion": conclusion, "checkSuite": {"app": {"databaseId": app}}}


def fake_gh(rulesets: list, pages: list, email: str = NOREPLY):
    """The API over these rulesets, with the checks of the commit cut in these pages."""
    def ask(args: list):
        path = args[1]
        if path == "graphql":
            after = [a for a in args if a.startswith("after=")]
            index = int(after[0][len("after="):]) if after else 0
            page = {"pageInfo": {"hasNextPage": index + 1 < len(pages), "endCursor": str(index + 1)}, "nodes": pages[index]}
            return {"data": {"repository": {"object": {"statusCheckRollup": {"contexts": page}}}}}
        if path.startswith("repos/%s/rulesets?" % REPO):
            return [{"id": one["id"], "enforcement": one["enforcement"]} for one in rulesets]
        if path.startswith("repos/%s/rulesets/" % REPO):
            return next(one for one in rulesets if str(one["id"]) == path.rsplit("/", 1)[1])
        if path == "repos/%s/commits/%s" % (REPO, SHA):
            return {"commit": {"author": {"email": email}, "committer": {"email": "noreply@github.com"}}}
        raise AssertionError("unexpected call: %r" % (args,))
    return ask


def problems(rulesets: list, pages: list, **more) -> list:
    return pr.check(fake_gh(rulesets, pages, **more), REPO, "firefox-81", SHA, ["release"])[0]


FIXED = ruleset(1, [{"type": "deletion"}, {"type": "update"}, {"type": "non_fast_forward"}])
APPROVAL = ruleset(2, [asks_deployments("release"), asks_checks("checks / open-defects")])
NOREPLY_ONLY = ruleset(3, [{"type": "commit_author_email_pattern", "parameters": {"operator": "regex", "pattern": r"@users\.noreply\.github\.com$", "negate": False}},
                           {"type": "committer_email_pattern", "parameters": {"operator": "ends_with", "pattern": "@github.com", "negate": False}}], include=("~ALL",))
GREEN = [[run("checks / open-defects")]]


def cases() -> list:
    out = []

    def add(name, ok):
        out.append((name, bool(ok)))

    add("rules-ready: a commit that meets every ruleset of the tag passes", problems([FIXED, APPROVAL, NOREPLY_ONLY], GREEN) == [])
    # The first publish of firefox-79 (run 51850758956): the ruleset asked a check the commit did not have, and the tag was refused after the click.
    missing = problems([ruleset(2, [asks_checks("approved")])], GREEN)
    add("rules-ready: a required check that the commit does not have is red, by name", len(missing) == 1 and "`approved`" in missing[0] and "not among the checks" in missing[0])
    add("rules-ready: a required check that failed is red", ["FAILURE" in p for p in problems([APPROVAL], [[run("checks / open-defects", "FAILURE")]])] == [True])
    add("rules-ready: a required check that is still running is red", ["still running" in p for p in problems([APPROVAL], [[run("checks / open-defects", None)]])] == [True])
    add("rules-ready: a check of that name from another app does not count", len(problems([APPROVAL], [[run("checks / open-defects", app=7)]])) == 1)
    add("rules-ready: the checks of the commit are read to the last page", problems([APPROVAL], [[run("x")], GREEN[0]]) == [])
    add("rules-ready: a check the ruleset does not enforce on a new tag is not asked", problems([ruleset(2, [asks_checks("approved", on_create=False)])], GREEN) == [])
    add("rules-ready: an environment this run does not deploy to is red", ["`probe-env`" in p for p in problems([ruleset(2, [asks_deployments("probe-env")])], GREEN)] == [True])
    add("rules-ready: a rule the script does not know is red", ["`creation`" in p for p in problems([ruleset(2, [{"type": "creation"}])], GREEN)] == [True])
    add("rules-ready: an email the pattern refuses is red", len(problems([NOREPLY_ONLY], GREEN, email="someone@example.com")) == 1)
    add("rules-ready: a ruleset of other tags, and a disabled one, ask nothing",
        problems([ruleset(4, [asks_checks("approved-probe")], include=("refs/tags/probe-rule-*",)), ruleset(5, [{"type": "creation"}], enforcement="disabled")], GREEN) == [])

    jobs = yaml.safe_load((WORKFLOWS / "promote.yml").read_text(encoding="utf-8"))["jobs"]
    ready = [s for s in jobs["verify"]["steps"] if str(s.get("name", "")).startswith("rules-ready")]
    add("promote.yml: rules-ready asks the rulesets of the tag before the approval, on the commit of the run",
        len(ready) == 1 and 'promote_rules.py check --repo "$GITHUB_REPOSITORY" --tag "$TAG" --commit "$GITHUB_SHA" --deploys release' in ready[0]["run"]
        and "verify" in jobs["approved"]["needs"] and jobs["approved"]["environment"] == "release")
    add("promote.yml: the job that asks may read the checks of the commit", jobs["verify"]["permissions"].get("checks") == "read" and jobs["verify"]["permissions"].get("statuses") == "read")
    return out


def test_promote_rules() -> None:
    red = [name for name, ok in cases() if not ok]
    assert not red, red


def main() -> int:
    result = cases()
    for name, ok in result:
        print(("ok    " if ok else "FAIL  ") + name)
    print("%d/%d cases as expected" % (sum(ok for _, ok in result), len(result)))
    return 0 if all(ok for _, ok in result) else 1


if __name__ == "__main__":
    sys.exit(main())
