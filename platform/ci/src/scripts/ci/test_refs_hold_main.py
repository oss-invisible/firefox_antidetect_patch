#!/usr/bin/env python3
"""The branches a candidate is given hold the main it reads (scripts/ci/refs_hold_main.py), and the plan job asks it before anything else is built.

Candidate run 51970256450 was red on 35 jobs after more than an hour: its wrapper_ref was cut one minute before a merge to the wrapper's main, and the judge of the
counts reads main. A ref that lacks a commit of main is refused in the plan job, in seconds, with the commit it lacks. Held here in two parts:

  1. the script, on repositories that are histories in memory (the compare API and `git ls-remote` are injected: no network): a ref that lacks a commit of main is
     red and the commit is named, for the core, the wrapper and the branch of the series; a ref on the line engine/firefox-N of the engine being built passes;
     a line that is merged or of another engine lets nothing pass; a read that cannot be made is never a pass;
  2. release.yml: the job `plan` runs it in the step that makes the plan, after the step that pins the mains and before the plan itself, with what it judges.

    python3 scripts/ci/test_refs_hold_main.py
"""
from __future__ import annotations

import contextlib
import copy
import fnmatch
import io
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
ROOT = HERE.parents[1]
WORKFLOWS = ROOT / ".github" / "workflows"

import refs_hold_main as rhm  # noqa: E402

SERIES, CORE, WRAPPER = "o/series", rhm.CORE_REPOSITORY, rhm.WRAPPER_REPOSITORY


def sha(name: str) -> str:
    """The 40 hex of a commit of the fake histories."""
    return name.encode("ascii").hex().ljust(40, "0")[:40]


class World:
    """Three repositories as histories in memory: a ref (or the sha of its head) is the list of the commits it contains, the oldest first."""

    def __init__(self, line=None, line_name="engine/firefox-80", broken=False, tags=(78, 79)):
        package = {"main": ["p1", "p2", "p3"], "old": ["p1", "k1"], "fresh": ["p1", "p2", "p3", "k2"], "on-line": ["p1", "p2", "l1", "k3"]}
        series = {"main": ["s1", "s2", "s3"], "old": ["s1", "x1"], "fresh": ["s1", "s2", "s3", "x2"]}
        self.refs = {SERIES: series, CORE: dict(package), WRAPPER: dict(package)}
        if line is not None:
            for repository in (CORE, WRAPPER):
                self.refs[repository][line_name] = line
        self.broken, self.tags, self.asked = broken, tags, []

    def history(self, repository, ref):
        refs = self.refs[repository]
        if ref in refs:
            return refs[ref]
        return next(commits for commits in refs.values() if sha(commits[-1]) == ref)

    def head(self, repository, ref):
        return sha(self.refs[repository][ref][-1])

    def compare(self, repository, base, head):
        self.asked.append((repository, base, head))
        if self.broken:
            raise rhm.LookupFailed("gh api gave no answer")
        have = set(self.history(repository, base))
        extra = [c for c in self.history(repository, head) if c not in have]
        return {"ahead_by": len(extra), "commits": [{"sha": sha(c), "commit": {"message": "subject of %s\n\nbody" % c}} for c in extra]}

    def ls_remote(self, repository, *patterns):
        self.asked.append((repository, *patterns))
        names = ["refs/tags/firefox-%d" % n for n in self.tags] + ["refs/tags/firefox-%d^{}" % n for n in self.tags] if repository == SERIES else []
        heads = {"refs/heads/%s" % name: sha(commits[-1]) for name, commits in self.refs[repository].items()}
        listed = [(sha("t1"), name) for name in names] + [(head, name) for name, head in heads.items()]
        return "".join("%s\t%s\n" % (head, name) for head, name in listed if any(fnmatch.fnmatchcase(name, p) for p in patterns))

    def judge(self, core_ref="", wrapper_ref="", ref="refs/heads/main", run="main", kind="candidate"):
        return rhm.judge(SERIES, kind, ref, self.head(SERIES, run), core_ref, wrapper_ref, self.head(SERIES, "main"), self.head(CORE, "main"),
                         self.head(WRAPPER, "main"), self.compare, self.ls_remote)


def has(lines: list, *texts) -> bool:
    return any(all(t in line for t in texts) for line in lines)


def pinned_step_problems(doc: dict) -> list:
    """What is wrong with the way the job `plan` of release.yml asks refs_hold_main.py; empty when it asks in the right place with what it must."""
    steps = (((doc.get("jobs") or {}).get("plan") or {}).get("steps")) or []
    at = [i for i, st in enumerate(steps) if "refs_hold_main.py" in str(st.get("run", ""))]
    if len(at) != 1:
        return ["the job plan has %d steps that run refs_hold_main.py, not one" % len(at)]
    step, problems = steps[at[0]], []
    pins = next((i for i, st in enumerate(steps) if st.get("id") == "pins"), None)
    if pins is None or not pins < at[0]:
        problems.append("the step does not come after the step that pins the mains")
    if step.get("id") != "plan":
        problems.append("the check is not in the step that makes the plan, which is the one reader of the refs as given")
    if "if" in step or "continue-on-error" in step:
        problems.append("the step can be skipped or can fail without stopping the job")
    wanted = {"GH_TOKEN": "${{ github.token }}", "KIND": "${{ inputs.kind }}", "CORE_REF": "${{ inputs.core_ref }}",
              "WRAPPER_REF": "${{ inputs.wrapper_ref }}", "SERIES_MAIN": "${{ steps.pins.outputs.series_main }}",
              "CORE_MAIN": "${{ steps.pins.outputs.core_main }}", "WRAPPER_MAIN": "${{ steps.pins.outputs.wrapper_main }}"}
    for name, value in wanted.items():
        if (step.get("env") or {}).get(name) != value:
            problems.append("the step is not handed %s as %s" % (name, value))
    lines = [line.strip() for line in str(step.get("run", "")).replace("\\\n", " ").splitlines()]
    command = next((i for i, line in enumerate(lines) if "refs_hold_main.py" in line and not line.startswith("#")), None)
    if command is None:
        return problems + ["the step names refs_hold_main.py and does not run it"]
    before = lines[:command]
    if "set -e" not in before:
        problems.append("the step goes on when the command fails: no set -e before it")
    if any("release_plan.py" in line and not line.startswith("#") for line in before):
        problems.append("the plan is made before the refs are judged")
    if any('WRAPPER_REF="$WRAPPER_MAIN"' in line for line in before):
        problems.append("the wrapper ref is replaced before it is judged")
    run = lines[command]
    for option, variable in (("--series", "GITHUB_REPOSITORY"), ("--kind", "KIND"), ("--ref", "GITHUB_REF"), ("--sha", "GITHUB_SHA"), ("--core-ref", "CORE_REF"),
                             ("--wrapper-ref", "WRAPPER_REF"), ("--series-main", "SERIES_MAIN"), ("--core-main", "CORE_MAIN"), ("--wrapper-main", "WRAPPER_MAIN")):
        if '%s "$%s"' % (option, variable) not in run:
            problems.append("the command does not give %s \"$%s\"" % (option, variable))
    if "||" in run or "&&" in run or ";" in run or "|" in run:
        problems.append("the command line does more than the check, and could swallow its exit code")
    return problems


def cases() -> list:
    out: list = []
    add = lambda name, ok: out.append((name, bool(ok)))  # noqa: E731
    lacks = (sha("p3")[:12], "subject of p3", "merge main into the branch")

    code, lines = World().judge(wrapper_ref="old")
    add("a wrapper_ref that lacks commits of main is red, and the line names each commit and what to do",
        code == 1 and has(lines, "::error::FAIL wrapper_ref 'old'", WRAPPER, "2 commit(s)", sha("p2")[:12], *lacks))
    code, lines = World().judge(core_ref="old")
    add("a core_ref that lacks a commit of main is red and names the core", code == 1 and has(lines, "::error::FAIL core_ref 'old'", CORE, *lacks))
    world = World()
    code, lines = world.judge(core_ref="fresh", wrapper_ref="fresh")
    add("refs that hold main are green, and no line is asked for", code == 0 and not has(lines, "::") and not any(a[1].startswith("refs/") for a in world.asked))
    code, lines = World().judge(core_ref="old", wrapper_ref="old", ref="refs/heads/latitude/x", run="old")
    add("every ref is judged: three old refs give three FAIL lines", code == 1 and sum("::error::FAIL" in line for line in lines) == 3)

    world = World()
    code, lines = world.judge(core_ref="", wrapper_ref="main")
    add("no ref, or the name main, on a run of main reads nothing", code == 0 and not world.asked)
    world = World()
    code, lines = world.judge(core_ref="old", wrapper_ref="old", ref="refs/heads/latitude/x-red-on-old", run="old", kind="red-on-old")
    add("kind=red-on-old runs old code on purpose: nothing is judged", code == 0 and not world.asked)

    code, lines = World().judge(ref="refs/heads/latitude/x", run="old")
    add("a branch of the series that lacks a commit of series main is red and names it",
        code == 1 and has(lines, "::error::FAIL the branch of this run", "refs/heads/latitude/x", sha("s2")[:12], "subject of s3"))
    code, lines = World().judge(ref="refs/heads/latitude/x", run="fresh")
    add("a branch of the series that holds series main is green", code == 0 and has(lines, "holds series main"))
    world = World()
    code, lines = world.judge(ref="refs/heads/main", run="old")
    add("a run on main is not refused when main moved after its commit", code == 0 and not world.asked)

    own = ["p1", "p2", "l1"]
    for name in ("engine/firefox-80", "engine/firefox-80-proof"):
        code, lines = World(line=own, line_name=name).judge(wrapper_ref="on-line", core_ref="on-line")
        add("a ref on the line %s of the engine being built passes, with the commits of main it lacks said" % name,
            code == 0 and has(lines, "::warning::wrapper_ref 'on-line'", name, *lacks[:2]) and has(lines, "::warning::core_ref 'on-line'", name))
    code, lines = World(line=own).judge(wrapper_ref="engine/firefox-80")
    add("the line itself passes", code == 0)
    code, lines = World(line=own).judge(wrapper_ref="old")
    add("a ref that does not hold the line is red as before", code == 1)
    code, lines = World(line=["p1", "p2"]).judge(wrapper_ref="on-line")
    add("a line that is merged (no commit of its own) lets nothing pass", code == 1 and has(lines, "::error::FAIL wrapper_ref 'on-line'", *lacks))
    code, lines = World(line=own, line_name="engine/firefox-79").judge(wrapper_ref="on-line")
    add("the line of another engine lets nothing pass", code == 1)
    code, lines = World(line=own, line_name="engine/firefox-801").judge(wrapper_ref="on-line")
    add("a line of an engine whose number only starts the same lets nothing pass", code == 1)

    code, lines = World(broken=True).judge(wrapper_ref="old")
    add("a read that cannot be made is exit 2, never a pass", code == 2 and has(lines, "::error::FAIL could not read"))
    code, lines = World(tags=()).judge(wrapper_ref="old")
    add("a series whose engine tags cannot be read is exit 2 for a ref that lacks main", code == 2)
    world = World()
    world.compare = lambda *a: {"status": "ahead"}
    add("an answer of compare without ahead_by is exit 2", world.judge(wrapper_ref="old")[0] == 2)

    world, printed = World(), io.StringIO()
    argv = ["--series", SERIES, "--kind", "candidate", "--ref", "refs/heads/main", "--sha", world.head(SERIES, "main"), "--core-ref", "", "--wrapper-ref", " old ",
            "--series-main", world.head(SERIES, "main"), "--core-main", world.head(CORE, "main"), "--wrapper-main", world.head(WRAPPER, "main")]
    with contextlib.redirect_stdout(printed):
        code = rhm.main(argv, world.compare, world.ls_remote)
    add("the command line exits 1 and prints the FAIL line as an annotation", code == 1 and printed.getvalue().startswith("::error::FAIL wrapper_ref 'old'"))

    called = []

    def answered(cmd, **kwargs):
        called.append(cmd)
        return subprocess.CompletedProcess(cmd, 0, stdout=json.dumps({"ahead_by": 0, "commits": []}), stderr="")

    real = rhm.git_network.run
    rhm.git_network.run = answered
    try:
        answer = rhm.gh_compare("o/r", "latitude/80-x", "a" * 40)
    finally:
        rhm.git_network.run = real
    add("the compare API is asked with gh, the slashes of a ref kept, and what it answers is returned",
        called == [["gh", "api", "repos/o/r/compare/latitude/80-x...%s" % ("a" * 40)]] and answer == {"ahead_by": 0, "commits": []})

    import yaml
    release = yaml.safe_load((WORKFLOWS / "release.yml").read_text(encoding="utf-8"))
    problems = pinned_step_problems(release)
    add("release.yml: the job plan refuses a ref that lacks main, after the pins and before the plan%s" % ("" if not problems else " (%s)" % "; ".join(problems)),
        not problems)

    def mutated(change):
        doc = copy.deepcopy(release)
        steps = doc["jobs"]["plan"]["steps"]
        at = next((i for i, st in enumerate(steps) if "refs_hold_main.py" in str(st.get("run", ""))), None)
        if at is None:
            return False
        change(steps, at)
        return bool(pinned_step_problems(doc))

    def rewritten(change):
        return mutated(lambda steps, at: steps[at].update({"run": change(steps[at]["run"])}))

    add("release.yml without the check is red", mutated(lambda steps, at: steps.pop(at)))
    add("release.yml with the step skippable is red", mutated(lambda steps, at: steps[at].update({"if": "inputs.kind != 'candidate'"})))
    add("release.yml with a ref not handed to the step is red", mutated(lambda steps, at: steps[at]["env"].pop("CORE_REF")))
    add("release.yml with the step before the pins is red", mutated(lambda steps, at: steps.insert(0, steps.pop(at))))
    add("release.yml with the failure of the check ignored is red", rewritten(lambda run: run.replace("set -e", "set +e")))
    add("release.yml with the check after the plan is red",
        rewritten(lambda run: "set -e\npython3 scripts/release_plan.py\n" + run[len("set -e\n"):]))
    return out


def main() -> int:
    failures = 0
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
        failures += not ok
    print("%d/%d cases as expected" % (len(found) - failures, len(found)))
    return 1 if failures else 0


def test_refs_hold_main():
    bad = [name for name, ok in cases() if not ok]
    assert not bad, bad


if __name__ == "__main__":
    sys.exit(main())
