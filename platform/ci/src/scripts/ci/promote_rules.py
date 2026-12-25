#!/usr/bin/env python3
"""What promote.yml asks of the repository before it makes a release tag, and what it removes first.

    promote_rules.py check --repo <owner/name> --tag firefox-<N> --commit <sha> --deploys release
    promote_rules.py drop-draft --repo <owner/name> --tag firefox-<N>

GitHub checks the rulesets of a tag only when the tag is made, which is after the approval. `check` asks before it: every active tag ruleset that covers the tag has to
be met by the commit. Its required checks are green among the ones GitHub counts on the commit (statusCheckRollup: the jobs of a run started by hand are not there),
its required environments are among the ones this run deploys to, its email patterns hold on the commit, and a rule this script does not know is red.
A publish is started seconds after the merge, when the checks of the push to main may still be on their way: a required check that is not there yet, or still
running, is read again every 15 seconds for up to 10 minutes. One that finished and is not green is red at once.

`drop-draft`: a publish that stopped half way leaves a draft release of the tag. A draft a run made (author github-actions) is removed; a draft of anybody else is
left where it is and the publish stops, because a second release of the same tag would not be told apart from it.
"""
from __future__ import annotations

import argparse
import fnmatch
import json
import re
import subprocess
import sys
import time

# Rules that act on a tag that exists already: a release makes a new one (rules-ready refuses a tag that is there).
ON_AN_EXISTING_TAG = ("deletion", "non_fast_forward", "update")
EMAIL_RULES = {"commit_author_email_pattern": "author", "committer_email_pattern": "committer"}
RUN_AUTHOR = "github-actions[bot]"
WAIT_SECONDS, EVERY_SECONDS = 600, 15
ROLLUP = """query($owner:String!,$name:String!,$oid:GitObjectID!,$after:String){
  repository(owner:$owner,name:$name){object(oid:$oid){... on Commit{statusCheckRollup{contexts(first:100,after:$after){
    pageInfo{hasNextPage endCursor}
    nodes{__typename ... on CheckRun{name conclusion checkSuite{app{databaseId}}} ... on StatusContext{context state}}
}}}}}}"""


def gh(args: list, attempts: int = 3) -> object:
    for attempt in range(1, attempts + 1):
        done = subprocess.run(["gh", *args], capture_output=True, text=True, encoding="utf-8")
        if done.returncode == 0:
            return json.loads(done.stdout) if done.stdout.strip() else None
        if attempt == attempts:
            raise SystemExit("::error::gh %s: %s" % (" ".join(args[:2]), done.stderr.strip()))
        time.sleep(5 * attempt)


def covers(conditions: dict, ref: str) -> bool:
    names = (conditions or {}).get("ref_name") or {}

    def hit(pattern: str) -> bool:
        return pattern == "~ALL" or fnmatch.fnmatchcase(ref, pattern)

    return any(map(hit, names.get("include", []))) and not any(map(hit, names.get("exclude", [])))


def rulesets_of(ask, repo: str, ref: str) -> list:
    listed = ask(["api", "repos/%s/rulesets?includes_parents=true&targets=tag&per_page=100" % repo])
    if len(listed) >= 100:
        raise SystemExit("::error::100 tag rulesets or more: the list is not whole")
    full = [ask(["api", "repos/%s/rulesets/%s" % (repo, one["id"])]) for one in listed if one.get("enforcement") == "active"]
    return [one for one in full if covers(one.get("conditions"), ref)]


def checks_of(ask, repo: str, sha: str) -> list:
    """(name, conclusion, app id) of everything GitHub counts on the commit."""
    owner, name = repo.split("/")
    found, after = [], None
    while True:
        args = ["api", "graphql", "-f", "query=" + ROLLUP, "-f", "owner=" + owner, "-f", "name=" + name, "-f", "oid=" + sha]
        if after:
            args += ["-f", "after=" + after]
        rollup = ask(args)["data"]["repository"]["object"]["statusCheckRollup"]
        if rollup is None:
            return found
        page = rollup["contexts"]
        for node in page["nodes"]:
            if node["__typename"] == "CheckRun":
                found.append((node["name"], node["conclusion"], ((node.get("checkSuite") or {}).get("app") or {}).get("databaseId")))
            else:
                found.append((node["context"], None if node["state"] in ("PENDING", "EXPECTED") else node["state"], None))
        if not page["pageInfo"]["hasNextPage"]:
            return found
        after = page["pageInfo"]["endCursor"]


def matches(operator: str, pattern: str, text: str) -> bool:
    if operator == "starts_with":
        return text.startswith(pattern)
    if operator == "ends_with":
        return text.endswith(pattern)
    if operator == "contains":
        return pattern in text
    return re.search(pattern, text) is not None


def unmet(required: list, checks: list, sha: str) -> tuple:
    """(problems of the required checks, whether time can still solve every one of them)."""
    problems, finished_red = [], False
    for where, context, app in required:
        results = [conclusion for name, conclusion, by in checks if name == context and (app is None or by == app)]
        if not results:
            problems.append("%s asks the check `%s`: it is not among the checks of %s" % (where, context, sha))
        elif any(result != "SUCCESS" for result in results):
            problems.append("%s asks the check `%s`: on %s it is %s" % (where, context, sha, ", ".join(sorted({result or "still running" for result in results}))))
            finished_red = finished_red or any(result not in ("SUCCESS", None) for result in results)
    return problems, bool(problems) and not finished_red


def check(ask, repo: str, tag: str, sha: str, deploys: list) -> tuple:
    """(problems, names of the rulesets that cover the tag)."""
    rulesets = rulesets_of(ask, repo, "refs/tags/" + tag)
    problems, required, commit = [], [], None
    for ruleset in rulesets:
        where = "the ruleset «%s» (%s)" % (ruleset["name"], ruleset["id"])
        for rule in ruleset.get("rules", []):
            kind, asked = rule["type"], rule.get("parameters") or {}
            if kind in ON_AN_EXISTING_TAG:
                continue
            if kind == "required_deployments":
                for environment in asked.get("required_deployment_environments", []):
                    if environment not in deploys:
                        problems.append("%s asks a deployment to the environment `%s`, which this run does not make" % (where, environment))
            elif kind == "required_status_checks":
                if not asked.get("do_not_enforce_on_create"):
                    required += [(where, one["context"], one.get("integration_id")) for one in asked.get("required_status_checks", [])]
            elif kind in EMAIL_RULES:
                commit = ask(["api", "repos/%s/commits/%s" % (repo, sha)]) if commit is None else commit
                email = commit["commit"][EMAIL_RULES[kind]]["email"]
                if matches(asked.get("operator"), asked.get("pattern", ""), email) == bool(asked.get("negate")):
                    problems.append("%s: the %s email of %s does not pass" % (where, EMAIL_RULES[kind], sha))
            else:
                problems.append("%s has the rule `%s`, which this step cannot check: teach it to promote_rules.py before the publish" % (where, kind))
    if required:
        deadline = time.monotonic() + WAIT_SECONDS
        while True:
            not_met, may_still_pass = unmet(required, checks_of(ask, repo, sha), sha)
            if problems or not may_still_pass or time.monotonic() >= deadline:   # what is red for another rule stays red: no wait
                break
            print("rules-ready: not met yet, read again in %d seconds: %s" % (EVERY_SECONDS, "; ".join(not_met)), flush=True)
            time.sleep(EVERY_SECONDS)
        problems += not_met
    return problems, [ruleset["name"] for ruleset in rulesets]


def drafts_of(ask, repo: str, tag: str) -> list:
    found, number = [], 1
    while True:
        page = ask(["api", "repos/%s/releases?per_page=100&page=%d" % (repo, number)])
        found += [one for one in page if one["draft"] and one["tag_name"] == tag]
        if len(page) < 100:
            return found
        number += 1


def drop_draft(ask, repo: str, tag: str) -> int:
    drafts = drafts_of(ask, repo, tag)
    foreign = [one for one in drafts if (one.get("author") or {}).get("login") != RUN_AUTHOR]
    for one in foreign:
        print("::error::a draft release of %s that no run made is there (id %s, by %s): it is left as it is, remove it by hand and promote again"
              % (tag, one["id"], (one.get("author") or {}).get("login")))
    if foreign:
        return 1
    for one in drafts:
        ask(["api", "-X", "DELETE", "repos/%s/releases/%s" % (repo, one["id"])])
        print("removed the draft release %s of %s that an earlier publish left" % (one["id"], tag))
    return 0


def main(argv=None, ask=gh) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    one = commands.add_parser("check")
    one.add_argument("--repo", required=True)
    one.add_argument("--tag", required=True)
    one.add_argument("--commit", required=True)
    one.add_argument("--deploys", action="append", default=[])
    other = commands.add_parser("drop-draft")
    other.add_argument("--repo", required=True)
    other.add_argument("--tag", required=True)
    args = parser.parse_args(argv)
    if args.command == "drop-draft":
        return drop_draft(ask, args.repo, args.tag)
    problems, names = check(ask, args.repo, args.tag, args.commit, args.deploys)
    for problem in problems:
        print("::error::" + problem)
    if not problems:
        print("rules-ready: %s is met by %s (%s)" % (args.tag, args.commit, "; ".join(names) or "no ruleset covers it"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
