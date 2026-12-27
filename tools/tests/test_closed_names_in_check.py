"""series-01: `engine.py check` reads every line of the series for the name of a source file of a closed directory (tools/closed.py name_problems),
the rule that only the jobs that fetch the closed files ran, on GitHub, so a line that named one was seen after the push.

  * with `--closed <dest>=<dir>` a line that names a file of the directory is red, with where and without the name;
  * outside GitHub Actions a CLOSED.json with no directory is red too, and the failure and `next:` give the command;
  * under GitHub Actions a CLOSED.json with no directory is left alone: the job `rules` has no closed files.

    python -m pytest -q tools/tests/test_closed_names_in_check.py
"""
import json
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import engine  # noqa: E402

FOLDER = "fingerprint/x"
DEST = "gfx/shut"
INSIDE = "ZzToyInside.cpp"
CLOSED = {"dest": DEST, "repo": "owner/shut", "path": "firefox/gfx/shut", "commit": "a" * 40, "tree_sha256": "b" * 64, "gtest_suites": []}
AGAIN = "python tools/engine.py check --closed %s=<dir>" % DEST


@pytest.fixture
def series(tmp_path, monkeypatch):
    """(document, directory): a series of one folder with a CLOSED.json, and the directory of its closed files. `check` runs on it through its other
    rules silenced; the text written to `document` is what the series says."""
    root = tmp_path / "series"
    (root / FOLDER).mkdir(parents=True)
    (root / "SERIES").write_text(FOLDER + "\n", encoding="utf-8")
    (root / FOLDER / "CLOSED.json").write_text(json.dumps(CLOSED), encoding="utf-8")
    (root / "docs").mkdir()
    directory = tmp_path / "shut"
    directory.mkdir()
    (directory / INSIDE).write_text("int a;\n", encoding="utf-8")
    for name, value in (("problems", []), ("contract_problems", ([], 0, 0)), ("series_folders", []), ("declared_exceptions", 0), ("untestable_hooks", 0)):
        monkeypatch.setattr(engine, name, lambda *a, value=value: value)
    monkeypatch.setattr(engine.folders, "problems", lambda *a: [])
    monkeypatch.setattr(engine, "ROOT", root)
    return root / "docs" / "a.md", directory


def checked(capsys, directories=None):
    code = engine.check(closed_dirs=directories)
    return code, capsys.readouterr().out


@pytest.mark.parametrize("actions", [False, True])
def test_a_line_that_names_a_file_of_the_closed_directory_is_red_in_check(series, monkeypatch, capsys, actions):
    document, directory = series
    document.write_text("one\nsee %s\n" % INSIDE, encoding="utf-8")
    monkeypatch.setenv("GITHUB_ACTIONS", "true") if actions else monkeypatch.delenv("GITHUB_ACTIONS", raising=False)
    code, out = checked(capsys, {DEST: directory})
    assert code == 1, out
    assert "FAIL docs/a.md:2: it names a source file of the closed directory of %s/CLOSED.json" % FOLDER in out, out
    assert "ZzToy" not in out, out


def test_a_series_that_names_no_file_of_the_directory_is_green_with_it(series, monkeypatch, capsys):
    document, directory = series
    document.write_text("the closed directory\n", encoding="utf-8")
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)
    code, out = checked(capsys, {DEST: directory})
    assert code == 0 and out.startswith("ok: "), out


def test_on_the_pc_a_closed_dest_with_no_directory_is_red_with_the_command(series, monkeypatch, capsys):
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)
    code, out = checked(capsys)
    assert code == 1, out
    failing = [line for line in out.splitlines() if line.startswith("FAIL %s/CLOSED.json: " % FOLDER)]
    assert len(failing) == 1, out
    assert "no --closed directory is given for %s" % DEST in failing[0]
    assert "run `%s`" % AGAIN in failing[0] and "firefox/gfx/shut in a checkout of owner/shut at commit %s" % CLOSED["commit"] in failing[0], failing[0]
    assert out.strip().splitlines()[-1] == "next: " + AGAIN, out


def test_under_github_actions_a_closed_dest_with_no_directory_is_left_to_the_job_that_has_it(series, monkeypatch, capsys):
    monkeypatch.setenv("GITHUB_ACTIONS", "true")
    code, out = checked(capsys)
    assert code == 0 and out.startswith("ok: "), out


def test_the_front_door_names_the_directories_in_the_check_it_asks_for(series, monkeypatch, capsys):
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)
    head = "c" * 40
    monkeypatch.setattr(engine, "upstream", lambda: {"mozilla_tag": "TAG", "source_branch": "work", "exported_from": head})
    monkeypatch.setattr(engine, "git", lambda *a, **k: (head + "\n").encode())
    monkeypatch.setattr(engine, "head_verdict", lambda *a: "verify would pass: the series rebuilds the head exactly")
    engine.front_door(Path("src"))
    assert capsys.readouterr().out.strip().splitlines()[-1] == "next: " + AGAIN
