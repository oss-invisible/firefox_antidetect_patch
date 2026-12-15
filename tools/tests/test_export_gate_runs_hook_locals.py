"""The export gate runs `engine.py hook-locals` on the series it has just written (hook-02 point 3, C16, and C17).

`check` does not read the whole function of Mozilla's file at the tag: only `hook-locals --source` does, and the pull request round runs it. Until
the gate ran it too, the first push of a branch the export built was the one to find a hook that passes a local of Mozilla's function. Now the
gate runs it in the scratch tree, on the series the export wrote (never on the old one), with the tag of the scratch UPSTREAM.json read from the
objects of the source:

  * a hook that passes a local of the function, outside an anchor, stops the gate before the checkout is touched, with the failure line of the judge;
  * a hook that passes a parameter, or `this`, lets it through, and the gate prints `export gate: hook-locals: ... in <t> s`;
  * a run that cannot happen is red, never a pass: a tag the source does not have (the command would read nothing and every hook would pass), an
    engine that crashes, a green exit that does not print its `ok:` line, a series with no mozilla_tag.

The source is a small repository whose tag has one Mozilla file with one function; the series is the real tools with one folder.

    python -m pytest -q tools/tests/test_export_gate_runs_hook_locals.py
"""
import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import engine  # noqa: E402
import export_gate  # noqa: E402
from test_export_gate_tests_what_it_writes import FOLDER, TAG, git, make_series, snapshot, worktrees  # noqa: E402,F401  (fixtures)
from test_hook_locals import hunk, patch  # noqa: E402

MOZILLA_FILE = "dom/base/Foo.cpp"
FUNCTION = "void Foo::Bar(int aX) {"
MOZILLA_SOURCE = FUNCTION + "\n  int local = aX + 1;\n  Use(local);\n}\n"
MARK = "  // STEALTH-HOOK(%s)" % FOLDER


def hooks_patch(argument: str) -> str:
    """A hook in the body of Foo::Bar, an `if` that passes `argument` (a hook of one statement is an anchor, which may pass a local); the hunk shows the
    whole function."""
    return patch(MOZILLA_FILE, hunk(1, 1, [" " + FUNCTION, "   int local = aX + 1;", "+  if (StealthSkip(%s)) {%s" % (argument, MARK), "+    return;", "+  }",
                                           "   Use(local);", " }"], FUNCTION))


RED_PATCH, GREEN_PATCH = hooks_patch("local"), hooks_patch("aX")


@pytest.fixture
def world(tmp_path):
    """(series, source, head): the source's tag has Foo.cpp; the series is the real tools with one folder, committed, origin/main its head."""
    source = tmp_path / "firefox"
    source.mkdir()
    git(source, "init", "-q")
    git(source, "config", "core.autocrlf", "false")
    (source / MOZILLA_FILE).parent.mkdir(parents=True)
    (source / MOZILLA_FILE).write_bytes(MOZILLA_SOURCE.encode())
    git(source, "add", ".")
    git(source, "commit", "-qm", "upstream")
    git(source, "tag", TAG)
    return make_series(tmp_path, [FOLDER]), source, git(source, "rev-parse", "HEAD")


def put(series: Path, text: str) -> Path:
    """The series with the folder in SERIES and `text` as its hooks.patch (what the export would have written)."""
    (series / "SERIES").write_text(FOLDER + "\n", encoding="utf-8", newline="\n")
    (series / FOLDER / "hooks.patch").write_text(text, encoding="utf-8", newline="\n")
    return series


# --------------------------------------------------------------------------------------------------------------- the step alone
def test_a_hook_that_passes_a_local_of_mozillas_function_is_red_with_the_message_of_the_judge(world, capsys):
    series, source, _ = world
    found = export_gate.run_hook_locals(put(series, RED_PATCH), source)
    assert len(found) == 1, found
    line = str(found[0])
    assert line.startswith("FAIL %s/hooks.patch, %s" % (FOLDER, MOZILLA_FILE)) and "C16" in line and "(at line 3: local)" in line, line
    assert line.endswith("Rule: docs/decisions/hook-02-shape-and-contract.md"), line
    out = capsys.readouterr().out
    assert out.startswith("export gate: hook-locals: 1 red in ") and out.endswith(" s\n"), out


def test_a_hook_that_passes_a_parameter_is_green_and_the_time_is_printed(world, capsys):
    series, source, _ = world
    assert export_gate.run_hook_locals(put(series, GREEN_PATCH), source) == []
    out = capsys.readouterr().out
    assert out.startswith("export gate: hook-locals: ok: ") and TAG in out and " in " in out and out.endswith(" s\n"), out


def test_the_local_is_found_from_the_whole_function_at_the_tag_not_from_the_lines_the_hunk_shows(world):
    """The hunk shows only the hook and one line: the declaration of `local` is read from the tag's objects in the source."""
    series, source, _ = world
    narrow = patch(MOZILLA_FILE, hunk(3, 3, ["+  if (StealthSkip(local)) {" + MARK, "+    return;", "+  }", "   Use(local);", " }"], FUNCTION))
    found = export_gate.run_hook_locals(put(series, narrow), source)
    assert len(found) == 1 and "C16" in str(found[0]), found


def test_a_tag_the_source_does_not_have_is_red_not_a_pass(world):
    series, source, _ = world
    put(series, GREEN_PATCH)
    (series / "UPSTREAM.json").write_text(json.dumps({"mozilla_tag": "FIREFOX_999_0_RELEASE"}), encoding="utf-8")
    found = export_gate.run_hook_locals(series, source)
    assert len(found) == 1, found
    assert "cannot run" in found[0] and "the tag FIREFOX_999_0_RELEASE of UPSTREAM.json is not in the source repository" in found[0], found
    assert "a rule that cannot run is not a pass" in found[0] and "Rule: docs/decisions/series-01-export-is-the-only-writer.md" in found[0], found


@pytest.mark.parametrize("upstream", [{}, {"mozilla_tag": ""}, {"mozilla_tag": None}, {"mozilla_tag": 159}])
def test_a_series_with_no_readable_mozilla_tag_is_red_not_a_pass(world, upstream):
    series, source, _ = world
    put(series, GREEN_PATCH)
    (series / "UPSTREAM.json").write_text(json.dumps(upstream), encoding="utf-8")
    found = export_gate.run_hook_locals(series, source)
    assert len(found) == 1 and "has no mozilla_tag" in found[0] and "cannot run" in found[0], found


def test_an_engine_that_crashes_is_red_not_a_pass(world):
    series, source, _ = world
    put(series, GREEN_PATCH)
    (series / "tools" / "hook_contract.py").write_text("raise SystemExit(3)\n", encoding="utf-8")
    found = export_gate.run_hook_locals(series, source)
    assert len(found) == 1 and "did not run to its verdict (exit 3)" in found[0], found
    assert "Rule: docs/decisions/series-01-export-is-the-only-writer.md" in found[0], found


def test_a_green_exit_that_does_not_print_its_ok_line_is_red_not_a_pass(world, monkeypatch):
    series, source, _ = world
    put(series, GREEN_PATCH)
    import subprocess
    monkeypatch.setattr(export_gate, "_run", lambda command, cwd, compare_base=None: subprocess.CompletedProcess(command, 0, "", ""))
    found = export_gate.run_hook_locals(series, source)
    assert len(found) == 1 and "did not run to its verdict (exit 0): no output" in found[0], found


def test_the_command_is_the_engine_of_the_tree_it_judges_with_the_tag_of_that_tree(world, monkeypatch):
    series, source, _ = world
    put(series, GREEN_PATCH)
    seen = []
    import subprocess

    def fake(command, cwd, compare_base=None):
        seen.append((command[1:], cwd))
        return subprocess.CompletedProcess(command, 0, "ok: no hook passes a local\n", "")
    monkeypatch.setattr(export_gate, "_run", fake)
    assert export_gate.run_hook_locals(series, source) == []
    assert seen == [(["-B", "tools/engine.py", "hook-locals", "--against", TAG, "--source", str(source)], series)], seen


# --------------------------------------------------------------------------------------------------------------- inside the gate
@pytest.fixture
def written_ok(monkeypatch):
    """The gate with the rules that are not under test green (the engine tree's tests, check, tools/tests): the series the export writes is a
    folder with a hooks.patch, and hook-locals runs for real in the scratch tree."""
    monkeypatch.setattr(export_gate, "run_engine_tree_tests", lambda source, head, root=None: [])
    monkeypatch.setattr(export_gate, "run_series_check", lambda tree, news=None, compare_base=None: ([], []))
    monkeypatch.setattr(export_gate, "run_series_tests", lambda tree, tolerate=None, todo=None, compare_base=None: [])


def write_of(text: str):
    def write(scratch: Path) -> None:
        put(scratch, text)
    return write


def run(world, text):
    series, source, head = world
    with engine.rebased(series):
        export_gate.gate(source, head, write_of(text), series)


def test_the_gate_refuses_a_hook_that_passes_a_local_and_leaves_the_checkout_as_it_was(world, written_ok, capsys):
    series, _, _ = world
    before, status = snapshot(series), git(series, "status", "--porcelain", "--ignored")
    with pytest.raises(SystemExit) as stopped:
        run(world, RED_PATCH)
    message = str(stopped.value)
    assert "export refused: red on the series it would write" in message and "FAIL %s/hooks.patch, %s" % (FOLDER, MOZILLA_FILE) in message, message
    assert "C16" in message and "(at line 3: local)" in message and "\nnext: " in message, message
    assert "export gate: hook-locals: 1 red in " in capsys.readouterr().out
    assert snapshot(series) == before and git(series, "status", "--porcelain", "--ignored") == status
    assert len(worktrees(series)) == 1, "no scratch tree was registered"


def test_the_gate_lets_a_hook_that_passes_a_parameter_through_and_says_how_long_it_took(world, written_ok, capsys):
    series, _, _ = world
    run(world, GREEN_PATCH)
    assert (series / FOLDER / "hooks.patch").read_text(encoding="utf-8") == GREEN_PATCH
    out = capsys.readouterr().out
    assert "export gate: hook-locals: ok: " in out and "green on the series written" in out, out


def test_the_gate_refuses_when_hook_locals_cannot_run(world, written_ok, monkeypatch):
    series, source, head = world
    git(source, "tag", "-d", TAG)
    before = snapshot(series)
    with pytest.raises(SystemExit) as stopped:
        run(world, GREEN_PATCH)
    assert "cannot run" in str(stopped.value) and TAG in str(stopped.value), str(stopped.value)
    assert snapshot(series) == before


def test_hook_locals_runs_on_the_scratch_series_after_the_write_and_before_the_tests(world, monkeypatch):
    series, source, head = world
    order = []
    monkeypatch.setattr(export_gate, "run_engine_tree_tests", lambda source, head, root=None: [])
    monkeypatch.setattr(export_gate, "run_series_check", lambda tree, news=None, compare_base=None: order.append("check") or ([], []))
    monkeypatch.setattr(export_gate, "run_hook_locals", lambda tree, source, compare_base=None: order.append(("hook-locals", tree != series)) or [])
    monkeypatch.setattr(export_gate, "run_series_tests", lambda tree, tolerate=None, todo=None, compare_base=None: order.append("tests") or [])
    run(world, GREEN_PATCH)
    assert order == ["check", ("hook-locals", True), "tests"], order
