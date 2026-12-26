#!/usr/bin/env python3
"""The branches a candidate is given hold the main it reads: said in seconds, not by the judges at the end of the run.

The judges of a run read `main` (the pins of main_pins.py: the list of suites, the registry of the tests), whatever branch the run tests. A branch cut before the
last merge to main lacks what they ask for, and the run is red on many jobs after more than an hour (candidate run 51970256450: wrapper_ref was cut one minute
before a merge to the wrapper's main, 35 jobs red). So the plan job runs this script right after it pins the mains:

  * `--wrapper-ref` and `--core-ref`, when given and not `main`: the ref must contain the pinned main of that repository;
  * the branch of the run itself, when it is not main: its commit must contain the pinned main of the series.

A line of the candidate's engine counts as main: a ref that holds the head of `engine/firefox-<N>` (or `engine/firefox-<N>-...`) of its repository passes, N the
engine this run builds (the last firefox-N tag of the series, plus one), and the log says which commits of main it lacks. A line that has no commit of its own (it is
merged: its head is an old commit of main) is not a line, or every branch cut after it would pass.

Nothing is judged for kind=red-on-old, which runs old code on purpose. A push to main and the schedule give no ref and run on main itself.

Exit codes: 0 green, 1 a refusal (a FAIL line per ref, with the commits it lacks and the next thing to do), 2 a read that could not be made (never a pass).
The runners of the two reads (the compare API, `git ls-remote`) are injected, so the tests never reach the network.
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from typing import Callable
from urllib.parse import quote

import git_network
import main_pins
from main_pins import CORE_REPOSITORY, WRAPPER_REPOSITORY, LookupFailed, LsRemote, Refusal, check_sha, git_ls_remote

#: The runner of the compare API: (repository, base, head) -> the answer, which tells what `head` holds that `base` does not (`ahead_by`, `commits`).
Compare = Callable[[str, str, str], dict]
#: How many of the missing commits a FAIL line names.
NAMED = 5
ENGINE_TAG = re.compile(r"refs/tags/firefox-([0-9]+)(\^\{\})?")


def gh_compare(repository: str, base: str, head: str) -> dict:
    """`gh api repos/<repository>/compare/<base>...<head>`, with the run's token; a `gh` that fails (after its tries) is a LookupFailed."""
    path = "repos/%s/compare/%s...%s" % (repository, quote(base, safe="/"), quote(head, safe="/"))
    try:
        done = git_network.run(["gh", "api", path], capture_output=True, text=True, encoding="utf-8")
        return json.loads(done.stdout)
    except subprocess.CalledProcessError as exc:
        raise LookupFailed("gh api %s failed: %s" % (path, (exc.stderr or "").strip() or exc.returncode)) from None
    except (subprocess.SubprocessError, OSError, ValueError) as exc:
        raise LookupFailed("gh api %s failed: %s" % (path, exc)) from None


def missing(compare: Compare, repository: str, ref: str, commit: str) -> tuple:
    """(how many commits `commit` brings that `ref` does not contain, the first of them as "<sha> <subject>")."""
    answer = compare(repository, ref, commit)
    try:
        count = answer["ahead_by"]
        named = ["%s %s" % (c["sha"][:12], (c["commit"]["message"].splitlines() or [""])[0]) for c in answer["commits"][:NAMED]]
    except (KeyError, TypeError, AttributeError):
        raise LookupFailed("the answer of compare %s...%s of %s has no ahead_by and commits" % (ref, commit, repository)) from None
    if not isinstance(count, int):
        raise LookupFailed("the answer of compare %s...%s of %s has ahead_by %r" % (ref, commit, repository, count))
    return count, named


def said(count: int, named: list) -> str:
    return "%s%s" % ("; ".join(named), "" if count <= len(named) else "; and %d more" % (count - len(named)))


def engine_of_this_run(series: str, ls_remote: LsRemote) -> int:
    """N of the engine this run builds: the last firefox-N tag of the series, plus one (what the plan makes of the last release)."""
    numbers = [int(m.group(1)) for line in ls_remote(series, "refs/tags/firefox-*").splitlines()
               for m in [ENGINE_TAG.fullmatch(line.partition("\t")[2].strip())] if m]
    if not numbers:
        raise LookupFailed("git ls-remote of %s lists no firefox-N tag" % series)
    return max(numbers) + 1


def lines_of(repository: str, number: int, ls_remote: LsRemote) -> list:
    """[(branch, sha)] of the lines of engine `number` in `repository`."""
    name = "engine/firefox-%d" % number
    found = []
    for line in ls_remote(repository, "refs/heads/%s" % name, "refs/heads/%s-*" % name).splitlines():
        sha, _, ref = line.partition("\t")
        branch = ref.strip()[len("refs/heads/"):]
        if ref.strip().startswith("refs/heads/") and (branch == name or branch.startswith(name + "-")):
            found.append((branch, sha.strip()))
    return found


def judge_package(option: str, repository: str, ref: str, pinned: str, series: str, compare: Compare, ls_remote: LsRemote) -> str:
    """What to say of one ref of a package when it holds; a Refusal when it does not."""
    count, named = missing(compare, repository, ref, pinned)
    if count == 0:
        return "%s '%s' of %s holds main %s" % (option, ref, repository, pinned[:12])
    number = engine_of_this_run(series, ls_remote)
    for branch, head in lines_of(repository, number, ls_remote):
        if missing(compare, repository, pinned, head)[0] == 0:
            continue    # merged: its head is a commit of main, holding it says nothing
        if missing(compare, repository, ref, head)[0] == 0:
            return ("::warning::%s '%s' of %s holds the line %s of this candidate, not main %s: it lacks %d commit(s) of main (%s), "
                    "and the judges read main" % (option, ref, repository, branch, pinned[:12], count, said(count, named)))
    raise Refusal("%s '%s' of %s" % (option, ref, repository), "%d commit(s) of main %s it does not contain (%s)" % (count, pinned[:12], said(count, named)),
                  "a ref that contains the main this run reads", "merge main into the branch, push it and run the workflow again")


def judge(series: str, kind: str, ref: str, sha: str, core_ref: str, wrapper_ref: str, series_main: str, core_main: str, wrapper_main: str,
          compare: Compare = gh_compare, ls_remote: LsRemote = git_ls_remote) -> tuple:
    """(exit code, the lines to print). Every ref is judged, so one run says all that is missing."""
    if kind == "red-on-old":
        return 0, ["not judged: kind=red-on-old runs old code on purpose"]
    code, lines = 0, []
    checks = []
    if ref != main_pins.BRANCH:
        def series_branch():
            count, named = missing(compare, series, check_sha("the commit of this run", sha), check_sha("series_main", series_main))
            if count == 0:
                return "the branch of this run (%s at %s) holds series main %s" % (ref, sha[:12], series_main[:12])
            raise Refusal("the branch of this run, %s at %s of %s" % (ref, sha[:12], series),
                          "%d commit(s) of main %s it does not contain (%s)" % (count, series_main[:12], said(count, named)),
                          "a branch that contains the main this run reads", "merge main into the branch, push it and run the workflow again")
        checks.append(series_branch)
    for option, repository, given, pinned, name in (("core_ref", CORE_REPOSITORY, core_ref, core_main, "core_main"),
                                                   ("wrapper_ref", WRAPPER_REPOSITORY, wrapper_ref, wrapper_main, "wrapper_main")):
        if given not in ("", "main"):
            checks.append(lambda o=option, r=repository, g=given, m=pinned, n=name: judge_package(o, r, g, check_sha(n, m), series, compare, ls_remote))
    for check in checks:
        try:
            lines.append(check())
        except Refusal as refusal:
            code = max(code, 1)
            lines.append("::error::%s" % refusal)
        except LookupFailed as error:
            code = 2
            lines.append("::error::FAIL could not read what a ref holds (%s). Fix: check the name of the ref and run it again; a read that cannot be made "
                         "is never a pass" % error)
    return code, lines or ["nothing to judge: no ref was given and the run is on main"]


def main(argv=None, compare: Compare = gh_compare, ls_remote: LsRemote = git_ls_remote) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--series", required=True, help="owner/repository of the series")
    parser.add_argument("--kind", required=True)
    parser.add_argument("--ref", required=True, help="the ref of the run (GITHUB_REF)")
    parser.add_argument("--sha", required=True, help="the commit of the run (GITHUB_SHA)")
    parser.add_argument("--core-ref", default="")
    parser.add_argument("--wrapper-ref", default="")
    parser.add_argument("--series-main", required=True)
    parser.add_argument("--core-main", required=True)
    parser.add_argument("--wrapper-main", required=True)
    a = parser.parse_args(argv)
    code, lines = judge(a.series, a.kind, a.ref, a.sha, a.core_ref.strip(), a.wrapper_ref.strip(), a.series_main, a.core_main, a.wrapper_main, compare, ls_remote)
    print("\n".join(lines))
    return code


if __name__ == "__main__":
    sys.exit(main())
