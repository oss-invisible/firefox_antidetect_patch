#!/usr/bin/env python3
"""cargo-tests.yml gives cargo no git repository.

cargo clones a git crate with all its submodules. gfx/wr asks jamienicol/gl-rs (OpenGL-Registry, ANGLE, WebGL), whose clone took 14 of the 18 minutes of the Windows leg of run
51970256450 and got it cancelled. The tag holds that very revision in third_party/rust, and servo/osmesa-src is only the headless backend of wrench, which no test builds. The
step of the workflow points the runner's copy of gfx/wr at the copies and takes wrench out of the workspace: this test runs that step's own script on a copy of gfx/wr's manifests
(the cases, in the job `tree`, which has the Firefox tree) and, for the row of the registry of the regressions, on a workspace written here: the series carries no Firefox tree.

    python3 scripts/ci/test_cargo_takes_no_git.py
"""
from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = ROOT / ".github" / "workflows" / "cargo-tests.yml"
WR = ROOT / "gfx" / "wr"
VENDORED = ROOT / "third_party" / "rust"
COPIES = "../../third_party/rust/gl_generator"


def git_dependencies(table: dict) -> list:
    """The names of every dependency of a manifest that carries a `git` key, in any table that names dependencies."""
    found = []
    for key, value in table.items():
        if isinstance(value, dict):
            found += [key] if "git" in value else git_dependencies(value)
    return found


def locked(lock: str, name: str) -> str:
    """The version a Cargo.lock has for a package (empty: none)."""
    found = re.search(r'^name = "%s"\r?\nversion = "([^"]+)"' % name, lock, re.M)
    return found.group(1) if found else ""


REVISION = "0123456789abcdef0123456789abcdef01234567"
# A workspace with the shapes the step rewrites: the git revision of gl_generator, and wrench with a git dependency of its own.
WRITTEN = {
    "Cargo.toml": '[workspace]\nmembers = [\n    "webrender",\n    "wrench",\n]\n\n[patch.crates-io]\n'
                  'gl_generator = { git = "https://github.com/jamienicol/gl-rs", rev = "%s" }\n' % REVISION,
    "webrender/Cargo.toml": '[package]\nname = "webrender"\n',
    "wrench/Cargo.toml": '[dependencies]\nosmesa-src = { git = "https://example.invalid/osmesa-src" }\n',
}
WRITTEN_LOCK = 'source = "git+https://github.com/jamienicol/gl-rs?rev=%s#%s"\n' % (REVISION, REVISION)


def manifests() -> dict:
    """gfx/wr's own manifests, by their path under gfx/wr."""
    return {p.relative_to(WR).as_posix(): p.read_bytes().decode("utf-8") for p in WR.rglob("Cargo.toml") if "target" not in p.relative_to(WR).parts}


def workflow_steps() -> tuple:
    """(the run of every step of cargo-tests.yml, the script of the step that rewrites gfx/wr, whether that step is the only one, before every cargo test, never skipped)."""
    import yaml

    steps = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))["jobs"]["cargo-tests"]["steps"]
    runs = [str(s.get("run", "")) for s in steps]
    mine = [i for i, run in enumerate(runs) if "gl_generator" in run and "sed -i" in run]
    tests = [i for i, run in enumerate(runs) if "cargo test" in run]
    step = steps[mine[0]] if len(mine) == 1 else {}
    held = len(mine) == 1 and bool(tests) and mine[0] < min(tests) and step.get("working-directory") == "gfx/wr" and "if" not in step and "continue-on-error" not in step
    return runs, str(step.get("run", "")), held


def run_step(script: str, lock: str, files: dict, added: str = "") -> tuple:
    """The step's script on a gfx/wr that holds `files` and on a root Cargo.lock: (exit code, output, the manifests the workspace has after it)."""
    with tempfile.TemporaryDirectory() as raw:
        tree = Path(raw)
        copy = tree / "gfx" / "wr"
        for path, text in files.items():
            (copy / path).parent.mkdir(parents=True, exist_ok=True)
            (copy / path).write_bytes(text.encode("utf-8"))
        if added:
            with open(copy / "webrender" / "Cargo.toml", "a", encoding="utf-8") as manifest:
                manifest.write('\n%s = { git = "https://example.invalid/repository" }\n' % added)
        (tree / "Cargo.lock").write_text(lock, encoding="utf-8", newline="\n")
        done = subprocess.run([shutil.which("bash") or "bash", "-c", script], cwd=copy, capture_output=True, text=True)
        after = {p.relative_to(copy).as_posix(): p.read_text(encoding="utf-8") for p in copy.rglob("Cargo.toml")}
    return done.returncode, done.stdout + done.stderr, after


def cases() -> list:
    out = []

    def add(title, ok, detail=""):
        out.append(("cargo takes no git: " + title + ("" if ok or not detail else " (%s)" % detail), bool(ok)))

    runs, script, held = workflow_steps()
    add("one step of cargo-tests.yml rewrites gfx/wr, before every cargo test, and cannot be skipped", held)
    tree = [run for run in runs if "git sparse-checkout set" in run]
    add("the sparse tree has third_party/rust/gl_generator and khronos_api, the copies the step points at",
        len(tree) == 1 and all("'/third_party/rust/%s/'" % crate in tree[0] for crate in ("gl_generator", "khronos_api")))

    lock = (ROOT / "Cargo.lock").read_text(encoding="utf-8")
    before = tomllib.loads((WR / "Cargo.toml").read_text(encoding="utf-8"))
    code, said, after = run_step(script, lock, manifests())
    root = tomllib.loads(after["Cargo.toml"])
    left = sorted(name for path, text in after.items() if not path.startswith("wrench/") for name in git_dependencies(tomllib.loads(text)))
    add("on gfx/wr's own manifests the step is green and leaves no git dependency: gl_generator on the copy of the tag, wrench alone out of the workspace",
        code == 0 and not left and root["patch"]["crates-io"]["gl_generator"] == {"path": COPIES}
        and root["workspace"]["members"] == [m for m in before["workspace"]["members"] if m != "wrench"] != before["workspace"]["members"],
        "exit %d, git dependencies left %s: %s" % (code, left, said[-300:]))

    wr_lock = (WR / "Cargo.lock").read_text(encoding="utf-8")
    generator = tomllib.loads((VENDORED / "gl_generator" / "Cargo.toml").read_text(encoding="utf-8"))
    api = tomllib.loads((VENDORED / "khronos_api" / "Cargo.toml").read_text(encoding="utf-8"))
    add("the copies are the versions gfx/wr/Cargo.lock asks for, and the vendored gl_generator reaches the vendored khronos_api by path",
        generator["package"]["version"] == locked(wr_lock, "gl_generator") and api["package"]["version"] == locked(wr_lock, "khronos_api")
        and generator["dependencies"]["khronos_api"].get("path") == "../khronos_api")

    code, said, _ = run_step(script, lock, manifests(), added="newcomer")
    add("a member that gains a git dependency turns the step red, and the output names it", code != 0 and "newcomer" in said, "exit %d" % code)
    revision = before["patch"]["crates-io"]["gl_generator"].get("rev", "")
    code, said, _ = run_step(script, lock.replace(revision, "0" * 40) if revision else "", manifests())
    add("a gl_generator revision the tag does not vendor turns the step red", bool(revision) and code != 0 and "ERROR" in said, "exit %d" % code)
    return out


def test_cargo_tests_gives_cargo_no_git_repository():
    """The row of the registry of the regressions runs this one, with no Firefox tree: the step's script on the workspace written above, then what it left."""
    _, script, held = workflow_steps()
    assert held, "cargo-tests.yml has no step that rewrites gfx/wr before every cargo test and cannot be skipped"
    code, said, after = run_step(script, WRITTEN_LOCK, WRITTEN)
    assert code == 0, said
    assert not [name for path, text in after.items() if not path.startswith("wrench/") for name in git_dependencies(tomllib.loads(text))]
    root = tomllib.loads(after["Cargo.toml"])
    assert root["patch"]["crates-io"]["gl_generator"] == {"path": COPIES}
    assert root["workspace"]["members"] == ["webrender"]


def main() -> int:
    failures = 0
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
        failures += not ok
    print("%d/%d cases as expected" % (len(found) - failures, len(found)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
