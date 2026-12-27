"""Does the profile reach our binaries as it reaches Mozilla's?  (python3 scripts/ci profile-use --leg LEG)

The profile is Mozilla's, recorded on Mozilla's build. A function gets it only if the profile has a record
under its name and its code is the profiled one: a static C or C++ function is named with the path of its
source file, and a function whose control flow differs (other compiler flags, a change of ours) is compiled
as if it had never run. Neither fails a build: the binary starts and renders slower, and nothing says why
once the warning is turned off.

This holds a build to Mozilla's own build of the same tag (scripts/ci/locks/upstream-<tag>.json and the
.mismatch.json.gz beside it, written by `upstream_toolchain.py lock` from that build's log): it ran in the
same source tree and object directory, so the names are the profile's, and every function compiled without
its record that Mozilla's build compiled with it is explained by a file the series touches:

  C and C++  the unit that compiled it depends on such a file, as the build's own dependency files and
             generated-file rules say (objdir/**/.deps/*.pp, backend.mk), or is listed by such a moz.build;
  Rust       the series touches its crate.

Any other is an error that names it: nothing of ours should have changed its code, so a flag, a path or a
toolchain did. The explained ones are what the engine's changes cost of the profile, the heaviest first
("weight": the count of the record thrown away). A header of the series that most units include explains most
of them: the report names the file each one is explained by. The functions are counted once each, from the
logs of the compile steps (the gtests are not shipped and their log is not read).

In release.yml the step does not fail the build job: it writes the leg's report (--out), and the job `profile-use` is red on what the reports
say or on a report that is not there (profile_use_verdict.py).
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import upstream_toolchain

import phase

#: The logs of the steps that compile what ships (phase.py and objects_first.py write them).
LOGS = ("objects.log", "build.log")
SHOWN = 25
#: Of the functions nothing explains, the console has every name and the run's summary this many.
SUMMARY_NAMES = 100
STATIC_PREFS = "StaticPrefList.yaml"
RULE = re.compile(r"^(.*?):(?:\s|$)")
STUB_OF = re.compile(r"^(\S+):\s+(\S+\.stub)\s*;")
STUB_RULE = re.compile(r"^(\S+\.stub):\s+(.*)$")


def slashes(path) -> str:
    return str(path).replace("\\", "/").rstrip("/")


def absolute(path: str) -> bool:
    return path.startswith("/") or os.path.isabs(path)


def first_rule(lines) -> list:
    """The prerequisites of the first rule of a dependency file, in its order."""
    words, started = [], False
    for line in lines:
        body = line.rstrip("\n")
        goes_on = body.endswith("\\")
        body = body[:-1] if goes_on else body
        if not started:
            m = RULE.match(body)
            if not m:
                continue
            started, body = True, body[m.end():]
        words += body.split()
        if not goes_on:
            break
    return words


class Build:
    """What an object directory says it compiled, and from what. A file is ("src"|"obj"|"", path), relative to
    the source tree or the object directory: each has two names in the job (scripts/ci/mozilla_paths.sh)."""

    def __init__(self, objdir: Path, srcdir: Path, mozinfo: dict):
        self.objroots = [slashes(r) for r in (os.path.realpath(objdir), mozinfo.get("topobjdir")) if r]
        self.srcroots = [slashes(r) for r in (os.path.realpath(srcdir), mozinfo.get("topsrcdir")) if r]
        self._real, self._deps = {}, {}
        self.units = {}         # a unit's name -> [(directory in the objdir, its dependency file)]
        self.generated = {}     # a generated file of the objdir -> what its rule makes it from
        self._walk(Path(objdir))

    def place(self, path: str) -> tuple:
        real = self._real.get(path)
        if real is None:
            real = self._real[path] = slashes(os.path.realpath(path))
        for kind, roots in (("obj", self.objroots), ("src", self.srcroots)):     # the objdir is inside the tree
            for root in roots:
                if real.startswith(root + "/"):
                    return kind, real[len(root) + 1:]
        return "", real

    def _walk(self, objdir: Path):
        for here, dirs, files in os.walk(objdir):
            rel = slashes(os.path.relpath(here, objdir))
            rel = "" if rel == "." else rel
            if os.path.basename(here) == ".deps":
                for name in files:
                    if name.endswith(".pp"):
                        self._unit(os.path.join(here, name), os.path.dirname(rel))
            elif "backend.mk" in files:
                self._rules(here, rel)

    def _unit(self, pp: str, directory: str):
        with open(pp, encoding="utf-8", errors="replace") as handle:
            deps = first_rule(handle)
        if not deps or not deps[0].lower().endswith(upstream_toolchain.C_SOURCES):
            return
        kind, path = self.place(os.path.join(os.path.dirname(os.path.dirname(pp)), deps[0]))
        for name in {path, path.rsplit("/", 1)[-1]}:      # a warning names its unit with its path or bare
            self.units.setdefault(name, []).append((directory, pp))

    def _rules(self, here: str, rel: str):
        """The GENERATED_FILES rules of a directory: `output: x.stub ;` and `x.stub: script inputs...`."""
        outputs, inputs = [], {}
        with open(os.path.join(here, "backend.mk"), encoding="utf-8", errors="replace") as handle:
            for line in handle:
                m = STUB_OF.match(line)
                if m:
                    outputs.append(m.groups())
                    continue
                m = STUB_RULE.match(line.rstrip("\n"))
                if m:
                    inputs[m.group(1)] = m.group(2).split()

        def resolve(word: str) -> tuple:
            for prefix, kind, base in (("$(srcdir)/", "src", rel), ("$(topsrcdir)/", "src", ""), ("$(DEPTH)/", "obj", "")):
                if word.startswith(prefix):
                    return kind, "/".join(p for p in (base, word[len(prefix):]) if p)
            if absolute(word):
                return self.place(word)
            return "obj", "/".join(p for p in (rel, word) if p)

        for output, stub in outputs:
            made_of = [resolve(w) for w in inputs.get(stub, []) if "$(" not in w or w.startswith("$(")]
            self.generated[resolve(output)[1]] = made_of

    def deps(self, pp: str) -> list:
        got = self._deps.get(pp)
        if got is None:
            base = os.path.dirname(os.path.dirname(pp))
            with open(pp, encoding="utf-8", errors="replace") as handle:
                got = self._deps[pp] = [self.place(os.path.join(base, word)) for word in first_rule(handle)]
        return got


def made_from(touched: set) -> dict:
    """{name of a generated file: the touched file it is generated from}, for the generators whose rules are not
    GENERATED_FILES (WebIDL, XPIDL, IPDL, the preprocessed .in)."""
    out = {}
    for path in sorted(touched):
        stem, dot, ext = path.rsplit("/", 1)[-1].rpartition(".")
        if ext == "webidl":
            names = [stem + "Binding.h", stem + "Binding.cpp"]
        elif ext == "idl":
            names = [stem + ".h"]
        elif ext in ("ipdl", "ipdlh"):
            names = [stem + side + suffix for side in ("", "Parent", "Child") for suffix in (".h", ".cpp")]
        elif ext == "in":
            names = [stem]
        else:
            names = []
        out.update((name, path) for name in names)
    return out


class Series:
    """Which of the files the series touches explains that a function's code differs."""

    def __init__(self, build: Build, touched: set, srcdir: Path):
        self.build, self.touched = build, touched
        self.made = made_from(touched)
        self.crates = touched_crates(srcdir, touched)
        self._files, self._units = {}, {}

    def source(self, kind: str, path: str, seen: set) -> set:
        """The touched files a dependency is, or is generated from."""
        if kind == "src":
            return {path} if path in self.touched else set()
        if kind != "obj" or path in seen:
            return set()
        got = self._files.get(path)
        if got is not None:
            return got
        seen.add(path)
        name = path.rsplit("/", 1)[-1]
        got = {self.made[name]} if name in self.made else set()
        if name.startswith("StaticPrefs_"):
            got |= {f for f in self.touched if f.rsplit("/", 1)[-1] == STATIC_PREFS}
        for one in self.build.generated.get(path, ()):
            got |= self.source(one[0], one[1], seen)
        self._files[path] = got
        return got

    def unit(self, unit: str) -> tuple:
        """(the touched files that explain the functions of a C or C++ unit, or why there is none)."""
        got = self._units.get(unit)
        if got is None:
            entries = self.build.units.get(self.build.place(unit)[1] if absolute(unit) else unit)
            files = set()
            for directory, pp in entries or ():
                listing = (directory + "/" if directory else "") + "moz.build"
                files |= {listing} & self.touched
                for kind, path in self.build.deps(pp):
                    files |= self.source(kind, path, set())
            why = None if files else "no file of the series among its dependencies" if entries else "no dependency file for its unit"
            # the sources first: they say more than a header
            got = self._units[unit] = (sorted(files, key=lambda f: (not f.lower().endswith(upstream_toolchain.C_SOURCES), f)), why)
        return got

    def __call__(self, kind: str, source: str, symbol: str) -> tuple:
        if kind == "cxx":
            return self.unit(source)
        hit = sorted(self.crates & ({source} | symbol_crates(symbol)))
        return (["crate %s" % c for c in hit], None if hit else "the series touches no file of its crate")


def symbol_crates(symbol: str) -> set:
    """The crates a Rust symbol of the legacy mangling is named after: its own, or those of the impl it is in."""
    m = re.match(r"_+ZN(\d+)", symbol)
    if not m:
        return set()
    first = symbol[m.end():m.end() + int(m.group(1))]
    if first.startswith("_$LT$"):
        return set(re.findall(r"(?:\$LT\$|\$u20\$|\$RF\$|\$LP\$)([A-Za-z0-9_]+)\.\.", first))
    return {first}


def touched_crates(srcdir: Path, touched: set) -> set:
    """The crates of the touched Rust files and manifests (the nearest Cargo.toml with a package)."""
    import tomllib
    out = set()
    for path in touched:
        name = path.rsplit("/", 1)[-1]
        if name == STATIC_PREFS:
            out.add("static_prefs")
        if not (name.endswith(".rs") or name == "Cargo.toml"):
            continue
        for directory in (Path(srcdir) / path).parents:
            manifest = directory / "Cargo.toml"
            if manifest.is_file():
                data = tomllib.loads(manifest.read_text(encoding="utf-8"))
                if "package" in data:
                    out |= {n.replace("-", "_") for n in (data["package"].get("name"), data.get("lib", {}).get("name")) if n}
                    break
            if directory == Path(srcdir):
                break
    return out


def touched_files(srcdir: Path, tag: str) -> set:
    """The files the series changes: the tree of tools/engine.py materialize against Mozilla's tag under it."""
    out = subprocess.run(["git", "-C", str(srcdir), "diff", "--name-only", "--no-renames", "refs/tags/%s" % tag, "HEAD"],
                         check=True, capture_output=True, encoding="utf-8").stdout
    return {line for line in out.split("\n") if line}


def judge(facts: dict, mozinfo: dict, found: dict, mozilla: dict, explain) -> tuple:
    """(what is wrong, the report, the report for the run's summary) of a build: the `mozinfo` of its object
    directory and the functions its logs name (upstream_toolchain.hash_mismatches), against the lock's `facts`
    and functions of Mozilla's build; `explain(kind, source, symbol)` is (files of the series, why none)."""
    wrong, report, summary = [], [], []

    def say(line, in_summary=True):
        report.append(line)
        if in_summary:
            summary.append(line)

    for fact, key in (("topsrcdir", "topsrcdir"), ("objdir", "topobjdir")):
        ours = mozinfo.get(key)
        say("%s: %s (Mozilla: %s)" % (key, ours, facts[fact]))
        if ours != facts[fact]:
            wrong.append("the build's %s is %s and Mozilla's is %s: the profile names every static C/C++ function "
                         "with Mozilla's paths" % (key, ours, facts[fact]))
    for kind, label in (("cxx", "C/C++"), ("rust", "Rust")):
        new = {pair: weight for pair, weight in found[kind].items()
               if (upstream_toolchain.unit_key(pair[0]), pair[1]) not in mozilla[kind]}
        explained, unexplained = [], []
        for (source, symbol), weight in sorted(new.items(), key=lambda item: (-item[1], item[0])):
            files, why = explain(kind, source, symbol)
            (explained if files else unexplained).append((weight, source, symbol, files or why))
        say("%s functions compiled without their profile record: %d (Mozilla: %d); not in Mozilla's: %d, of which "
            "%d explained by a file of the series, %d not" % (label, len(found[kind]), facts["mismatch"][kind],
                                                             len(new), len(explained), len(unexplained)))
        for weight, source, symbol, files in explained[:SHOWN]:
            more = " and %d more" % (len(files) - 3) if len(files) > 3 else ""
            say("    %10d  %s %s  <- %s%s" % (weight, source, symbol, ", ".join(files[:3]), more))
        if unexplained:
            say("%s functions nothing explains:" % label)
            for i, (weight, source, symbol, why) in enumerate(unexplained):
                say("    %10d  %s %s  (%s)" % (weight, source, symbol, why), in_summary=i < SUMMARY_NAMES)
            wrong.append("%d %s functions were compiled without their profile record, Mozilla's build compiled them "
                         "with it and no file of the series explains it, the heaviest: %s"
                         % (len(unexplained), label, "; ".join("%s %s" % (s, f) for _, s, f, _ in unexplained[:3])))
    if facts["mismatch"]["cxx"] and not found["cxx"]:
        wrong.append("the logs name no C/C++ mismatch at all, Mozilla's build has hundreds: the warning is off "
                     "(-Wno-backend-plugin) or the compile is not in these logs")
    return wrong, report, summary


def log_lines(paths: list):
    for path in paths:
        with path.open(encoding="utf-8", errors="replace") as handle:
            yield from handle


def of_the_build(a, lock: dict, mozilla: dict | None) -> tuple:
    """(what is wrong, the report, the report for the run's summary) of the leg's build, as judge()."""
    facts = upstream_toolchain.profile_use(lock, a.leg)
    mozinfo = a.objdir / "mozinfo.json"
    logs = [a.logs / name for name in LOGS]
    absent = [str(p) for p in [mozinfo] + logs if not p.is_file()]
    if absent:
        return ["not there: %s" % ", ".join(absent)], [], []
    mozinfo = json.loads(mozinfo.read_text(encoding="utf-8"))
    try:
        mozilla = mozilla or upstream_toolchain.mozilla_names(lock, a.leg)
        touched = touched_files(a.srcdir, lock["mozilla_tag"])
    except upstream_toolchain.UpstreamError as exc:
        return [str(exc)], [], []
    except subprocess.CalledProcessError as exc:
        return ["git cannot list what the series touches: %s" % exc.stderr.strip()], [], []
    if not touched:
        return ["the tree is Mozilla's tag %s with nothing of the series on it" % lock["mozilla_tag"]], [], []
    series = Series(Build(a.objdir, a.srcdir, mozinfo), touched, a.srcdir)
    return judge(facts, mozinfo, upstream_toolchain.hash_mismatches(log_lines(logs)), mozilla, series)


def main(argv, lock: dict | None = None, mozilla: dict | None = None) -> int:
    ap = argparse.ArgumentParser(prog="ci profile-use", description=__doc__.splitlines()[0])
    ap.add_argument("--leg", required=True, choices=sorted(upstream_toolchain.PLATFORMS))
    ap.add_argument("--logs", type=Path, default=Path("logs"))
    ap.add_argument("--objdir", type=Path, default=Path("obj-rel"))
    ap.add_argument("--srcdir", type=Path, default=Path("."))
    ap.add_argument("--out", type=Path, help="the leg's report, which the job `profile-use` judges (profile_use_verdict.py)")
    a = ap.parse_args(argv)
    wrong, report, summary = of_the_build(a, lock or upstream_toolchain.load_lock(), mozilla)
    if report:
        print("\n".join(report), flush=True)
        phase.summary("**%s** the profile's reach\n\n```\n%s\n```" % (a.leg, "\n".join(summary)))
    for line in wrong:
        print("::error::profile-use (%s): %s" % (a.leg, line), flush=True)
    if a.out:
        a.out.write_text(json.dumps({"leg": a.leg, "wrong": wrong, "report": report}, indent=1) + "\n", encoding="utf-8", newline="\n")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
