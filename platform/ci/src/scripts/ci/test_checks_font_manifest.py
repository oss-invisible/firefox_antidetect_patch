#!/usr/bin/env python3
"""The checks of the font manifest generator (scripts/test_gen_bundle_font_manifest.py) run in the series' checks, on every pull request and before the candidate's node.

The file is meant to be run directly (its own `main()` prints what it checked), on the tree's browser/fonts and with fontTools, and nothing ran it as a script: the tree job's pytest
step collects it with the others (scripts/ci/py_junit.py lists it), but a collection error there is a line among the errors of a junit, not a step that is red with its own output.
Now the step `The release scripts refuse what they must` of the job `tree` of checks.yml runs it with its siblings (test_make_seal.py, ...), after the pytest step has installed the
tools lock (which holds fontTools) and the tree is materialized. checks.yml is called by the series' pull-request round (series.yml of the series) and by release.yml, whose `node` needs it.

    python3 scripts/ci/test_checks_font_manifest.py
"""
from __future__ import annotations

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
WORKFLOWS = ROOT / ".github" / "workflows"
FILE = "scripts/test_gen_bundle_font_manifest.py"
STEP = "The release scripts refuse what they must"
SIBLINGS = ("scripts/validate_release.py --selftest", "scripts/test_make_seal.py", "scripts/test_check_upstream_source.py", "scripts/test_toolchain_parity.py",
            "scripts/test_upstream_toolchain.py", "scripts/test_memory_watch.py", "scripts/test_cpu_watch.py", "scripts/test_workflow_cache_rules.py")


def load(name: str) -> dict:
    import yaml
    return yaml.safe_load((WORKFLOWS / name).read_text(encoding="utf-8"))


def cases() -> list:
    out = []

    def add(name, ok):
        out.append((name, bool(ok)))

    tree = load("checks.yml")["jobs"]["tree"]
    steps = tree["steps"]
    step = next((s for s in steps if s.get("name") == STEP), {})
    lines = [l.strip() for l in str(step.get("run", "")).splitlines()]
    names = [s.get("name") for s in steps]
    materialize = "The source tree, the Mozilla tag with our series applied (tools/engine.py)"
    pytest_step = next((s for s in steps if s.get("name") == "Our python tests of the tree, as junit"), {})
    release = load("release.yml")["jobs"]
    add("checks, tree: the step `%s` runs %s once, as a script of its own, with its siblings still there; it binds (no `if`, no continue-on-error, no `|| true`, no `set +e`, "
        "the tree's root); it comes after the tree is materialized and after the step that installs the tools lock (fontTools); the job is the one release.yml calls and its "
        "`node` waits for; the file is in this tree with a `main()` that exits with its verdict" % (STEP, FILE),
        lines.count("python3 " + FILE) == 1 and all(("python3 " + s) in lines for s in SIBLINGS)
        and "if" not in step and "continue-on-error" not in step and "working-directory" not in step and "|| true" not in step["run"] and "set +e" not in step["run"]
        and step.get("shell") == "bash"
        and "materialize" in str(steps[names.index(materialize)].get("run", "")) and names.index(materialize) < names.index(STEP)
        and "pip install" in pytest_step.get("run", "") and "--require-hashes" in pytest_step["run"] and names.index(pytest_step["name"]) < names.index(STEP)
        and release["checks"]["uses"] == "./.github/workflows/checks.yml" and "checks" in release["node"]["needs"]
        and (ROOT / FILE).is_file() and "sys.exit(main())" in (ROOT / FILE).read_text(encoding="utf-8"))
    return out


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
