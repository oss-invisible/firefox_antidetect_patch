#!/usr/bin/env python3
"""profile_use.py and the paths it holds: a build gets the profile's records as Mozilla's build does.

  1. judge: a build in Mozilla's paths whose mismatched functions are Mozilla's passes; other paths, a function Mozilla's build
     compiled with its record and no file of the series explains (named, C/C++ and Rust apart) and a build whose logs name no
     mismatch at all (the warning turned off) are each said; the explained ones are listed, the heaviest first;
  2. the explanation, on an object directory as the build leaves it: a touched source, header, moz.build, input of a generated
     file or interface, a touched crate, and the units nothing of the series reaches;
  3. the step: it counts a function once across the logs of the compile steps, leaves the gtests' log out, takes the files the
     series touches from git, and is red without a log or without those files;
  4. the console leaves the mismatch lines to the log files;
  5. one pair of paths everywhere: the lock of Mozilla's build, the mozconfig's objdir, mozilla_paths.sh and release.yml's build job,
     whose steps run in Mozilla's source tree from the step that makes it on, and whose last word on a finished build is profile-use;
  6. its error: the step leaves a report and does not fail the build job, so that the gate and the gtests judge the binaries; the job
     `profile-use` (profile_use_verdict.py) is red on a report that says something is wrong or that is not there, and the verdict and the
     publish of the run wait for it.

    python3 scripts/ci/test_profile_use.py
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))

import mozconfig  # noqa: E402
import phase  # noqa: E402
import gh_expr  # noqa: E402
import profile_use as p  # noqa: E402
import profile_use_verdict as verdict  # noqa: E402
import upstream_toolchain as u  # noqa: E402

FACTS = {"topsrcdir": "/m/src", "objdir": "/m/obj", "mismatch": {"cxx": 2, "rust": 0}, "log_sha256": "0" * 64,
         "names_sha256": "2" * 64}
AS_MOZILLA = {"topsrcdir": "/m/src", "topobjdir": "/m/obj"}
LOCK = {"mozilla_tag": "TAG", "legs": {"linux-x86_64": {
    "rust_version": "1.95.0",
    "pgo": {"task": "P" * 22, "url": "%s/queue/v1/task/%s/artifacts/%s" % (u.TC, "P" * 22, u.PROFILE), "sha256": "1" * 64, "size": 1},
    "profile_use": FACTS}}}
#: Mozilla's build compiled two functions of db without their record.
MOZILLA = {"cxx": {("/m/src/db/a.c", "f0"), ("/m/src/db/a.c", "f1")}, "rust": set()}


def found(cxx: int, rust: int) -> dict:
    return {"cxx": {("/m/src/db/a.c", "f%d" % i): 3 for i in range(cxx)}, "rust": {("ron", "r%d" % i): 5 for i in range(rust)}}


def line(source: str, symbol: str, weight: int = 3) -> str:
    return ("0:22.31 W warning: %s: Function control flow change detected (hash mismatch) %s Hash = 7 up to %d count discarded "
            "[-Wbackend-plugin]\n" % (source, symbol, weight))


def nothing(kind, source, symbol):
    return [], "nothing"


def write(path: Path, text: str = ""):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def git(tree: Path, *args):
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
    subprocess.run(["git", "-C", str(tree), "-c", "user.name=t", "-c", "user.email=t@example.invalid"] + list(args),
                   check=True, capture_output=True, env=env)


def series_tree(tree: Path, before: dict, after: dict):
    """A source tree as materialize leaves it: Mozilla's files under the tag, the series' changes on top."""
    tree.mkdir(parents=True, exist_ok=True)
    git(tree, "init", "-q")
    for name, text in before.items():
        write(tree / name, text)
    git(tree, "add", "-A")
    git(tree, "commit", "-q", "--allow-empty", "-m", "mozilla")
    git(tree, "tag", "TAG")
    for name, text in after.items():
        write(tree / name, text)
    git(tree, "add", "-A")
    git(tree, "commit", "-q", "--allow-empty", "-m", "series")


def unit(objdir: Path, directory: str, obj: str, deps: list):
    """The dependency file of one compile, as clang writes it with -MD -MP."""
    text = "%s: \\\n  %s\n" % (obj, " \\\n  ".join(deps)) + "".join("%s:\n" % d for d in deps[1:])
    write(objdir / directory / ".deps" / (obj + ".pp"), text)


def job(tmp: Path, explained: bool = True) -> tuple:
    """(source tree, object directory inside it) of a small build: one touched file of each kind, and what uses it."""
    src = tmp / "src"
    before = {"db/a.c": "a", "db/b.c": "b", "db/h.h": "h", "gfx/g.cpp": "g", "gfx/moz.build": "m", "mod/in.yaml": "y",
              "mod/make.py": "p", "dom/Foo.webidl": "w", "rs/mine/Cargo.toml": '[package]\nname = "my-crate"\n',
              "rs/mine/src/lib.rs": "l", "plain/c.cpp": "c", "modules/libpref/init/StaticPrefList.yaml": "s"}
    after = {"db/b.c": "b2", "db/h.h": "h2", "gfx/moz.build": "m2", "mod/in.yaml": "y2", "dom/Foo.webidl": "w2",
             "rs/mine/src/lib.rs": "l2", "modules/libpref/init/StaticPrefList.yaml": "s2"} if explained else {"unused.txt": "x"}
    series_tree(src, before, after)
    obj = src / "obj-rel"
    write(obj / "dist" / "include" / "h.h.keep")
    try:
        os.symlink(src / "db" / "h.h", obj / "dist" / "include" / "h.h")
        header = "../dist/include/h.h"
    except OSError:      # a Windows account without the right to link: the same header under its own path
        header = str(src / "db" / "h.h").replace("\\", "/")
    at = lambda name: str(src / name).replace("\\", "/")
    write(obj / "db" / "Unified_c_db0.c")
    unit(obj, "db", "Unified_c_db0.o", ["Unified_c_db0.c", at("db/a.c"), at("db/b.c")])
    unit(obj, "db", "header.o", [at("db/header.c"), header])
    unit(obj, "gfx", "g.o", [at("gfx/g.cpp")])
    write(obj / "mod" / "backend.mk", "gen.h: gen.stub ;\ngen.stub: $(srcdir)/make.py $(srcdir)/in.yaml backend\n\t$(REPORT)\n")
    unit(obj, "mod", "gen.o", [at("mod/gen.cpp"), "gen.h"])
    unit(obj, "dom", "bind.o", [at("dom/bind.cpp"), str(tmp / "alias" / "dom" / "FooBinding.h").replace("\\", "/")])
    unit(obj, "plain", "c.o", [at("plain/c.cpp"), "StaticPrefs_dom.h"])
    unit(obj, "plain", "lone.o", [at("plain/lone.cpp")])
    write(obj / "mozinfo.json", json.dumps({"topsrcdir": "/m/src", "topobjdir": str(tmp / "alias").replace("\\", "/")}))
    return src, obj


def step(logs: dict, mozinfo: dict = AS_MOZILLA, explained: bool = True, tag: str = "TAG", out: bool = False) -> tuple:
    """(exit code, output, summary) of profile-use in a tree with these logs; with `out`, its report is in step.wrote."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp).resolve()
        src, obj = job(tmp, explained)
        (tmp / "logs").mkdir()
        write(obj / "mozinfo.json", json.dumps(mozinfo))
        for name, text in logs.items():
            (tmp / "logs" / name).write_text(text, encoding="utf-8")
        asked = ["--out", str(tmp / "report.json")] if out else []
        out, saved = io.StringIO(), os.environ.get("GITHUB_STEP_SUMMARY")
        os.environ["GITHUB_STEP_SUMMARY"] = str(tmp / "summary.md")
        try:
            with contextlib.redirect_stdout(out):
                code = p.main(["--leg", "linux-x86_64", "--logs", str(tmp / "logs"), "--objdir", str(obj), "--srcdir", str(src)] + asked,
                              lock=dict(LOCK, mozilla_tag=tag), mozilla=MOZILLA)
        finally:
            if saved is None:
                del os.environ["GITHUB_STEP_SUMMARY"]
            else:
                os.environ["GITHUB_STEP_SUMMARY"] = saved
        summary = tmp / "summary.md"
        step.wrote = json.loads((tmp / "report.json").read_text(encoding="utf-8")) if asked else None
        return code, out.getvalue(), summary.read_text(encoding="utf-8") if summary.is_file() else ""


def cases() -> list:
    out = []

    def case(name, ok):
        out.append((name, bool(ok)))

    wrong = lambda mozinfo, got: p.judge(FACTS, mozinfo, got, MOZILLA, nothing)[0]
    case("Mozilla's paths and Mozilla's mismatched functions: nothing to say", wrong(AS_MOZILLA, found(2, 0)) == [])
    for key, value in (("topsrcdir", "/home/runner/work/x"), ("topobjdir", "/m/src/obj-rel")):
        said = wrong(dict(AS_MOZILLA, **{key: value}), found(2, 0))
        case("another %s is said, with both paths" % key, len(said) == 1 and key in said[0] and value in said[0])
    said, report, _ = p.judge(FACTS, AS_MOZILLA, found(3, 0), MOZILLA, nothing)
    case("a C/C++ function Mozilla's build compiled with its record, unexplained: said, with its name",
         len(said) == 1 and "1 C/C++" in said[0] and "/m/src/db/a.c f2" in said[0])
    case("and the report says why", any("/m/src/db/a.c f2" in l and "(nothing)" in l for l in report))
    said = wrong(AS_MOZILLA, found(2, 1))
    case("a Rust function is said under Rust", len(said) == 1 and "1 Rust" in said[0] and "ron r0" in said[0])
    case("as many functions as Mozilla's but another one is said",
         len(wrong(AS_MOZILLA, {"cxx": {("/m/src/db/a.c", "f0"): 1, ("/m/src/db/a.c", "other"): 1}, "rust": {}})) == 1)
    chunk = {"cxx": {("Unified_cpp_x7.cpp", "g"): 1}, "rust": {}}
    case("a function of Mozilla's in another chunk of the unified sources is Mozilla's",
         p.judge(FACTS, AS_MOZILLA, chunk, {"cxx": {("Unified_cpp_x.cpp", "g")}, "rust": set()}, nothing)[0] == [])
    said = wrong(AS_MOZILLA, found(0, 0))
    case("no C/C++ mismatch at all is a warning turned off, not a perfect build", len(said) == 1 and "no C/C++ mismatch" in said[0])

    many = {"cxx": {("/m/src/x.cpp", "s%03d" % i): i for i in range(30)}, "rust": {}}
    said, report, summary = p.judge(FACTS, AS_MOZILLA, many, MOZILLA, lambda *_: (["a.cpp", "b.h", "c.h", "d.h"], None))
    listed = [l for l in report if "<-" in l]
    case("explained functions are not wrong, and counted", said == []
         and any("30 explained by a file of the series, 0 not" in l for l in summary))
    case("the 25 heaviest are listed, the heaviest first, each with its files",
         len(listed) == p.SHOWN == 25 and listed[0].split()[:3] == ["29", "/m/src/x.cpp", "s029"]
         and listed[-1].split()[2] == "s005" and listed[0].endswith("<- a.cpp, b.h, c.h and 1 more"))
    lone = {"cxx": {("/m/src/x.cpp", "u%03d" % i): 1 for i in range(p.SUMMARY_NAMES + 5)}, "rust": {}}
    _, report, summary = p.judge(FACTS, AS_MOZILLA, lone, MOZILLA, nothing)
    case("every unexplained function is in the console, the summary has the first hundred",
         sum("(nothing)" in l for l in report) == p.SUMMARY_NAMES + 5 and sum("(nothing)" in l for l in summary) == p.SUMMARY_NAMES)

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp).resolve()
        src, obj = job(tmp)
        touched = p.touched_files(src, "TAG")
        case("git says what the series touches", touched == {"db/b.c", "db/h.h", "gfx/moz.build", "mod/in.yaml", "dom/Foo.webidl",
                                                          "rs/mine/src/lib.rs", "modules/libpref/init/StaticPrefList.yaml"})
        build = p.Build(obj, src, json.loads((obj / "mozinfo.json").read_text(encoding="utf-8")))
        series = p.Series(build, touched, src)
        said = lambda source, symbol="f": series("cxx", source, symbol)
        absolute = str(src / "gfx" / "g.cpp").replace("\\", "/")
        case("a unified source is explained by a touched file it includes", said("Unified_c_db0.c") == (["db/b.c"], None))
        case("a unit, by a touched header it depends on", said("header.c")[0] == ["db/h.h"])
        case("a unit, by the moz.build that lists it; a warning may name it with its path", said(absolute) == (["gfx/moz.build"], None))
        case("a unit, by a touched input of a generated file it includes", said("gen.cpp")[0] == ["mod/in.yaml"])
        case("a unit, by a touched interface its binding is generated from, under the objdir's other name",
             said("bind.cpp")[0] == ["dom/Foo.webidl"])
        case("a unit, by the pref list its StaticPrefs header is generated from",
             said("c.cpp")[0] == ["modules/libpref/init/StaticPrefList.yaml"])
        case("a unit with no touched file among its dependencies is not explained",
             said("lone.cpp") == ([], "no file of the series among its dependencies"))
        case("a unit the build has no dependency file for is not explained",
             said("ghost.cpp") == ([], "no dependency file for its unit"))
        case("the touched crate explains its functions, in its own unit or in another's",
             series("rust", "my_crate", "_ZN8my_crate1fE")[0] == ["crate my_crate"]
             and series("rust", "gkrust", "_ZN42_$LT$my_crate..T$u20$as$u20$core..clone$GT$5cloneE")[0] == ["crate my_crate"])
        case("another crate's function is not explained", series("rust", "ron", "_ZN3ron2deE") == ([], "the series touches no file of its crate"))

    one, two = line("/m/src/db/a.c", "f0"), line("/m/src/db/a.c", "f1")
    code, text, summary = step({"objects.log": one + two, "build.log": one, "gtest.log": line("/m/src/t.c", "t") * 3})
    case("the step: a function in two logs is one, the gtests' log is not read", code == 0 and "profile record: 2 (Mozilla: 2)" in text)
    case("the step writes its numbers in the run's summary", "profile record: 2 (Mozilla: 2)" in summary)
    code, text, _ = step({"objects.log": one + two, "build.log": line("Unified_c_db0.c", "mine", 900)})
    case("the step passes a function a file of the series explains, and names both", code == 0 and "900  Unified_c_db0.c mine  <- db/b.c" in text)
    code, text, _ = step({"objects.log": one + two, "build.log": line("lone.cpp", "h")})
    case("the step is red on one nothing explains, with an error annotation",
         code == 1 and "::error::profile-use (linux-x86_64): 1 C/C++" in text and "lone.cpp h" in text)
    code, text, _ = step({"objects.log": one})
    case("the step is red without the build's log", code == 1 and "not there" in text and "build.log" in text)
    code, text, _ = step({"objects.log": one, "build.log": one}, tag="NOT_A_TAG")
    case("the step is red when git cannot say what the series touches", code == 1 and "git cannot list" in text)

    shown = io.StringIO()
    with contextlib.redirect_stdout(shown):
        phase.console(one)
        phase.console("0:22.32 W warning: a.c:1: unused variable 'x' [-Wunused-variable]\n")
    case("the console leaves the mismatch lines to the log file, and only those",
         "hash mismatch" not in shown.getvalue() and "unused variable" in shown.getvalue())

    lock = u.load_lock()
    facts = u.profile_use(lock, "linux-x86_64")
    src, obj = facts["topsrcdir"], facts["objdir"]
    case("both legs' retail builds ran in the same paths", all(
        (u.profile_use(lock, leg)["topsrcdir"], u.profile_use(lock, leg)["objdir"]) == (src, obj) for leg in u.PLATFORMS))
    case("the lock's functions of Mozilla's builds are there, as many as it counts", all(
        0 < len(u.mozilla_names(lock, leg)["cxx"]) <= u.profile_use(lock, leg)["mismatch"]["cxx"] for leg in u.PLATFORMS))
    case("the mozconfig's objdir is Mozilla's", mozconfig.OBJDIR == obj)
    script = (HERE / "mozilla_paths.sh").read_text(encoding="utf-8").splitlines()
    case("mozilla_paths.sh mounts Mozilla's paths", "SRC=%s" % src in script and "OBJ=%s" % obj in script)
    release = yaml.safe_load((ROOT / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8"))["jobs"]["build"]
    steps = release["steps"]
    names = [s.get("name", "") for s in steps]
    case("the build job's steps run in Mozilla's source tree", release.get("defaults", {}).get("run", {}).get("working-directory") == src)
    case("the build job's make reads Mozilla's objdir", release.get("env", {}).get("CI_OBJDIR") == obj)
    made = [i for i, s in enumerate(steps) if "scripts/ci/mozilla_paths.sh" in s.get("run", "")]
    case("one step makes the paths, from the workspace", len(made) == 1 and '"$GITHUB_WORKSPACE"' in steps[made[0]]["run"])
    before = [s for s in steps[:(made or [0])[0] + 1] if "run" in s]
    case("that step and every run step before it run in the workspace: Mozilla's path is not there yet",
         before and all(s.get("working-directory") == "${{ github.workspace }}" for s in before))
    case("and no later step goes back to it", all("working-directory" not in s for s in steps[(made or [0])[0] + 1:]))
    case("the paths are made before the source tree is", made and made[0] < next(i for i, n in enumerate(names) if n.startswith("The source tree")))
    asked = [s for s in steps if "scripts/ci profile-use" in s.get("run", "")]
    kept = [s for s in steps if "upload-artifact" in s.get("uses", "") and str(s.get("with", {}).get("name", "")).startswith("profile-use-")]
    others = [i for i, s in enumerate(steps) if "upload-artifact" in s.get("uses", "") and s not in kept]
    case("a finished build is held to Mozilla's, after its uploads",
         len(asked) == 1 and asked[0].get("if") == "needs.plan.outputs.stop_after == ''" and steps.index(asked[0]) > max(others))
    case("the step does not fail the build job: it writes the leg's report, and the two attempts that upload it come right after",
         len(asked) == 1 and asked[0].get("continue-on-error") is True and '--out "profile-use-$CI_LEG.json"' in asked[0]["run"]
         and len(kept) == 2 and steps[steps.index(asked[0]) + 1:] == kept
         and all(s["with"]["name"] == "profile-use-${{ matrix.leg }}" and s["with"]["path"] == "profile-use-${{ matrix.leg }}.json" for s in kept))

    matrix = {"include": [{"leg": leg} for leg in sorted(u.PLATFORMS)]}
    first, second = [row["leg"] for row in matrix["include"]]
    green = {leg: {"leg": leg, "wrong": [], "report": ["topsrcdir: /m/src"]} for leg in (first, second)}

    def judged(reports: dict, legs: dict = matrix) -> tuple:
        """(exit code, output) of the job `profile-use` on these reports, by leg; a text is written as it is, None leaves the file out."""
        with tempfile.TemporaryDirectory() as tmp:
            for leg, report in reports.items():
                if report is not None:
                    (Path(tmp) / ("profile-use-%s.json" % leg)).write_text(report if isinstance(report, str) else json.dumps(report), encoding="utf-8")
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                code = verdict.main(["--reports", tmp, "--matrix", json.dumps(legs)])
            return code, said.getvalue()

    code, text = judged(green)
    case("the job is green on a report of every leg with nothing wrong", code == 0 and first in text and second in text and "::error::" not in text)
    code, text = judged(dict(green, **{second: {"leg": second, "wrong": ["1 C/C++ functions"], "report": ["x"]}}))
    case("the job is red on a report that says something is wrong, with its leg and its words",
         code == 1 and "::error::profile-use (%s): 1 C/C++ functions" % second in text)
    code, text = judged(dict(green, **{second: None}))
    case("the job is red on a leg with no report: a missing file is never green", code == 1 and "::error::profile-use (%s): no report" % second in text)
    case("the job is red with no report at all", judged({})[0] == 1)
    case("the job is red on a report it cannot read, another leg's, or one that judged nothing",
         all(judged(dict(green, **{second: bad}))[0] == 1 for bad in
             ("{", "[]", {"leg": second}, green[first], {"leg": second, "wrong": "", "report": ["x"]}, {"leg": second, "wrong": [], "report": []})))
    case("the job is red when the plan's matrix names no leg", judged(green, {"include": []})[0] == 1)

    code, _, _ = step({"objects.log": one + two, "build.log": line("lone.cpp", "h")}, out=True)
    wrote = step.wrote
    case("the step writes what it says: a red one a report the job is red on",
         code == 1 and wrote["leg"] == "linux-x86_64" and len(wrote["wrong"]) == 1 and "1 C/C++" in wrote["wrong"][0] and wrote["report"]
         and judged({"linux-x86_64": wrote, "win-x86_64": green["win-x86_64"]})[0] == 1)
    code, _, _ = step({"objects.log": one + two, "build.log": one}, out=True)
    case("and a green one a report the job is green on",
         code == 0 and step.wrote["wrong"] == [] and judged({"linux-x86_64": step.wrote, "win-x86_64": green["win-x86_64"]})[0] == 0)
    code, _, _ = step({"objects.log": one}, out=True)
    case("a step that could not judge says why in its report", code == 1 and "not there" in step.wrote["wrong"][0])

    jobs = yaml.safe_load((ROOT / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8"))["jobs"]
    judge = jobs["profile-use"]
    runs = [s.get("run", "") for s in judge["steps"]]
    case("the job reads the reports of every leg and the plan's matrix, with no write scope and nothing that may fail",
         any("profile_use_verdict.py --reports profile-use --matrix \"$MATRIX\"" in r for r in runs)
         and any(s.get("with", {}).get("pattern") == "profile-use-*" and s["with"].get("merge-multiple") is True for s in judge["steps"])
         and judge["permissions"] == {"actions": "read", "contents": "read"} and "continue-on-error" not in judge
         and all("continue-on-error" not in s and "if" not in s for s in judge["steps"]))
    case("the verdict of the run and the publish wait for it",
         "profile-use" in jobs["verdict"]["needs"] and "profile-use" in jobs["publish"]["needs"]
         and "needs.profile-use.result == 'success'" in jobs["publish"]["if"])
    outputs = {"plan": {"kind": "candidate", "reuse_run_id": "", "gtests": "true", "gtest_filter": "StealthA.*", "stop_after": ""}}
    context = {"github": {"run_attempt": "1", "run_id": "7", "event_name": "workflow_dispatch", "event": {"inputs": {"kind": "candidate"}}},
               "inputs": {"kind": "candidate"}}
    ends = lambda **forced: gh_expr.jobs_after(jobs, dict({"plan": "success"}, **forced), context, outputs)
    got = ends(**{"profile-use": "failure"})
    case("a red profile with a green build: the gate and the gtests run, the verdict runs and reads it",
         all(got[j] == "success" for j in ("build", "gate", "gtest-cross", "gtest-linux", "verdict")) and got["profile-use"] == "failure")
    case("it judges a build with a red leg too", ends(build="failure")["profile-use"] == "success")
    return out


def main() -> int:
    got = cases()
    for name, ok in got:
        print("%s  %s" % ("ok  " if ok else "FAIL", name))
    good = sum(ok for _, ok in got)
    print("%d/%d cases as expected" % (good, len(got)))
    return 0 if good == len(got) else 1


if __name__ == "__main__":
    sys.exit(main())
