"""series-01 (docs/decisions/series-01-export-is-the-only-writer.md): the export gate runs tools/tests in one process, never in parallel workers.

A command line that asks pytest for workers (`-n auto` of pytest-xdist) starts one process per core: the series' tests then run on every core of
the machine that exports, and the gate needs a plugin that the checks' lock must carry. The gate runs `python -m pytest -q -rfE --tb=long
-p no:cacheprovider tools/tests`, and no command line of tools/ asks for workers.

This test reads the syntax tree (ast, never a comment) of every tools/*.py and tools/**/*.py outside tools/tests, finds each command line of
pytest (a list or tuple literal with the string "pytest" among its strings) and is red for every one that has a flag asking for workers:
`-n`, `-n<value>` (`-nauto`, `-n4`), `--numprocesses`, `--numprocesses=<value>`, `--dist`, `--dist=<value>`. Other flags (`-q`, `-rfE`,
`--no-header`) do not count. A first check is positive: the scan has to find the gate's own command line (the one with "tools/tests"), so a
renamed or moved line makes the test red instead of silently empty.

What it does not see: a command built from pieces (a `+`, a join, a list extended later), a command read from a variable of the environment
or from a file, and a flag put in a list that has no "pytest" string.

    python -m pytest -q -p no:cacheprovider tools/tests/test_the_export_gate_runs_tools_tests_in_one_process.py
"""
import ast
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from failure import fail  # noqa: E402

RULE = "series-01-export-is-the-only-writer"
GATE = "tools/export_gate.py"
# The flags of pytest that ask for parallel processes: the short one alone or with its value, the long ones alone or with `=<value>`.
WORKER_FLAG = re.compile(r"^(?:-n.*|--numprocesses(?:=.*)?|--dist(?:=.*)?)$")


def worker_flags(words):
    """The flags among `words` that ask pytest for parallel processes."""
    return [w for w in words if WORKER_FLAG.match(w)]


def pytest_command_lines(source):
    """[(line, words)] for every list or tuple literal of `source` (python text) with the string "pytest" among its strings."""
    found = []
    for node in ast.walk(ast.parse(source)):
        if isinstance(node, (ast.List, ast.Tuple)):
            words = [e.value for e in node.elts if isinstance(e, ast.Constant) and isinstance(e.value, str)]
            if "pytest" in words:
                found.append((node.lineno, words))
    return found


def tools_command_lines():
    """[(file:line, words)] over the files of tools/ that are not tests."""
    found = []
    for source in sorted((ROOT / "tools").rglob("*.py")):
        if "tests" in source.relative_to(ROOT / "tools").parts:
            continue
        where = source.relative_to(ROOT).as_posix()
        found += [("%s:%d" % (where, line), words) for line, words in pytest_command_lines(source.read_text(encoding="utf-8"))]
    return found


def test_no_pytest_command_line_of_tools_asks_for_workers():
    lines = tools_command_lines()
    gate = [where for where, words in lines if where.startswith(GATE + ":") and "tools/tests" in words]
    assert gate, "the scan finds no pytest command line with \"tools/tests\" among its words in %s: it cannot tell whether the gate asks for workers" % GATE
    bad = [fail(where, "the pytest command line %s asks for workers with %s" % (words, " ".join(worker_flags(words))),
                "remove %s from the command line so that tools/tests runs in one process" % " ".join(worker_flags(words)), RULE)
           for where, words in lines if worker_flags(words)]
    assert bad == [], "\n" + "\n".join(bad)


def test_the_flags_that_ask_for_workers_are_told_from_the_others():
    for words in (["pytest", "-n", "auto"], ["-m", "pytest", "-n4"], ["pytest", "-nauto"], ["pytest", "--numprocesses=2"],
                  ["pytest", "--numprocesses", "2"], ["pytest", "--dist", "loadfile"], ["pytest", "--dist=loadfile"]):
        assert worker_flags(words), words
    for words in (["-m", "pytest", "-q", "-rfE", "--tb=long", "-p", "no:cacheprovider", "tools/tests"], ["pytest", "--no-header"],
                  ["pytest", "-p", "no:cacheprovider"]):
        assert worker_flags(words) == [], words
    assert worker_flags(["pytest", "-n", "auto", "--dist=loadfile"]) == ["-n", "--dist=loadfile"]


def test_the_scan_finds_a_command_line_with_workers_and_not_a_list_without_pytest():
    asking = 'cmd = [sys.executable, "-m", "pytest", "-n", "auto", "tools/tests"]\n'
    found = pytest_command_lines(asking)
    assert found == [(1, ["-m", "pytest", "-n", "auto", "tools/tests"])] and worker_flags(found[0][1]) == ["-n"]
    one_process = 'cmd = (sys.executable, "-m", "pytest", "-q", "tools/tests")\n'
    found = pytest_command_lines(one_process)
    assert len(found) == 1 and worker_flags(found[0][1]) == []
    assert pytest_command_lines('cmd = ["git", "-n", "auto"]\n') == []
