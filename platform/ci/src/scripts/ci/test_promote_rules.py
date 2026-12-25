#!/usr/bin/env python3
"""promote_rules.py: what GitHub will ask when the release tag is made is asked before the approval, and the draft of a publish that stopped goes first.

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


class Clock:
    """Stands for the module `time` of promote_rules: a wait passes at once and is counted."""

    def __init__(self):
        self.seconds = 0

    def monotonic(self):
        return self.seconds

    def sleep(self, seconds):
        self.seconds += seconds
        assert self.seconds <= 3600, "a wait without end"


def waited(ask) -> tuple:
    """(problems, seconds waited) of the check over this API, under that clock."""
    real, pr.time = pr.time, Clock()
    try:
        return pr.check(ask, REPO, "firefox-81", SHA, ["release"])[0], pr.time.seconds
    finally:
        pr.time = real


def over_time(rulesets: list, readings: list) -> tuple:
    """(API, readings taken) of a commit whose checks change: reading n answers readings[n], the last one from then on."""
    taken = []

    def ask(args: list):
        if args[1] != "graphql":
            return fake_gh(rulesets, [[]])(args)
        taken.append(readings[min(len(taken), len(readings) - 1)])
        return fake_gh(rulesets, [taken[-1]])(args)

    return ask, taken


def problems(rulesets: list, pages: list, **more) -> list:
    return waited(fake_gh(rulesets, pages, **more))[0]


FIXED = ruleset(1, [{"type": "deletion"}, {"type": "update"}, {"type": "non_fast_forward"}])
APPROVAL = ruleset(2, [asks_deployments("release"), asks_checks("checks / open-defects")])
NOREPLY_ONLY = ruleset(3, [{"type": "commit_author_email_pattern", "parameters": {"operator": "regex", "pattern": r"@users\.noreply\.github\.com$", "negate": False}},
                           {"type": "committer_email_pattern", "parameters": {"operator": "ends_with", "pattern": "@github.com", "negate": False}}], include=("~ALL",))
GREEN = [[run("checks / open-defects")]]


def release(number: int, tag="firefox-81", draft=True, login="github-actions[bot]") -> dict:
    return {"id": number, "tag_name": tag, "draft": draft, "author": {"login": login}}


def dropped(releases: list) -> tuple:
    """(exit code, ids removed) of drop-draft over these releases, a hundred to a page."""
    removed = []

    def ask(args: list):
        if args[:3] == ["api", "-X", "DELETE"]:
            removed.append(int(args[3].rsplit("/", 1)[1]))
            return None
        number = int(args[1].rsplit("page=", 1)[1])
        return releases[(number - 1) * 100:number * 100]

    return pr.main(["drop-draft", "--repo", REPO, "--tag", "firefox-81"], ask=ask), removed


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

    # The publish starts seconds after the merge: the check of the push to main is born, and ends, while this step runs.
    ask, taken = over_time([APPROVAL], [[], [run("checks / open-defects", None)], GREEN[0]])
    add("rules-ready: a required check born after two readings is waited for, and passes", waited(ask) == ([], 30) and len(taken) == 3)
    ask, taken = over_time([APPROVAL], [[]])
    found, seconds = waited(ask)
    add("rules-ready: a required check that is never born is red by name after ten minutes",
        seconds == 600 and len(taken) == 41 and len(found) == 1 and "`checks / open-defects`" in found[0] and "not among the checks" in found[0])
    ask, taken = over_time([APPROVAL], [[run("checks / open-defects", "FAILURE")], GREEN[0]])
    found, seconds = waited(ask)
    add("rules-ready: a required check that finished red is red at the first reading", seconds == 0 and len(taken) == 1 and len(found) == 1 and "FAILURE" in found[0])
    status = ruleset(2, [{"type": "required_status_checks", "parameters": {"required_status_checks": [{"context": "legacy"}]}}])
    ask, taken = over_time([status], [[{"__typename": "StatusContext", "context": "legacy", "state": "PENDING"}], [{"__typename": "StatusContext", "context": "legacy", "state": "SUCCESS"}]])
    add("rules-ready: a pending commit status is waited for too", waited(ask) == ([], 15) and len(taken) == 2)

    add("drop-draft: the draft a run left of this tag is removed, and nothing else",
        dropped([release(1), release(2, tag="firefox-80"), release(3, tag="firefox-80", draft=False)]) == (0, [1]))
    add("drop-draft: a published release is not touched", dropped([release(1, draft=False)]) == (0, []))
    add("drop-draft: a draft no run made stays, and the publish stops", dropped([release(1), release(2, login="someone")]) == (1, []))
    add("drop-draft: a draft behind a whole first page is found", dropped([release(n, tag="v%d" % n, draft=False) for n in range(100)] + [release(500)]) == (0, [500]))

    jobs = yaml.safe_load((WORKFLOWS / "promote.yml").read_text(encoding="utf-8"))["jobs"]
    publish = [str(s.get("run", "")) for s in jobs["promote"]["steps"] if s.get("name") == "Publish"]
    add("promote.yml: Publish removes a left draft before it makes the release",
        len(publish) == 1 and 0 <= publish[0].find('promote_rules.py drop-draft --repo "$GITHUB_REPOSITORY" --tag "$TAG"') < publish[0].find('gh release create "$TAG"'))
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
