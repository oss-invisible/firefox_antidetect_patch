"""port-01: while the series is on another Mozilla tag than main, every hook of main is on the branch, or tools/lost-hooks.json says why."""
import inspect
import json

import pytest

import engine
import hook_contract

KEPT = "  StealthF(aWindow);  // STEALTH-HOOK(area/one)"
GONE = "  if (StealthG()) return;  // STEALTH-HOOK(area/one)"


def hook(line, file="dom/x.cpp", function="void F() {"):
    return {"file": file, "function": function, "kind": "cpp", "line": line}


MAIN = {"area/one": [hook(KEPT), hook(GONE)]}
BRANCH = {"area/one": [hook(KEPT)]}                  # the port lost GONE
ROW = {"folder": "area/one", "file": "dom/x.cpp", "line": GONE, "why": "Mozilla removed the function at the new tag"}


def problems(rows, main=MAIN, branch=BRANCH, ported=True, on_main=False):
    return [str(p) for p in hook_contract.lost_hook_problems(rows, main, branch, ported, on_main)]


def test_a_lost_hook_with_no_row_is_red():
    found = problems([])
    assert len(found) == 1 and "area/one/HOOKS.json of main, dom/x.cpp" in found[0] and "if (StealthG()) return;" in found[0], found


def test_a_row_with_its_reason_lets_the_hook_go():
    assert problems([ROW]) == []


@pytest.mark.parametrize("rows, kwargs, said", [
    ([dict(ROW, why=" ")], {}, "four texts"),
    ([{k: ROW[k] for k in ("folder", "file", "line")}], {}, "four texts"),
    ([ROW, ROW], {}, "another row names"),
    ([dict(ROW, line="StealthH();")], {}, "main has no such hook"),
    ([dict(ROW, folder="area/two")], {}, "main has no such hook"),
    ([ROW], {"main": BRANCH}, "main has no such hook"),          # main no longer has the hook
    ([ROW], {"branch": MAIN}, "the branch still has the hook"),
    ([ROW], {"ported": False}, "same Mozilla tag"),
])
def test_a_row_that_says_nothing_is_red(rows, kwargs, said):
    found = problems(rows, **kwargs)
    assert any("tools/lost-hooks.json" in p and said in p for p in found), found


def test_a_row_with_no_reason_does_not_cover_its_hook():
    found = problems([dict(ROW, why="")])
    assert any("the port lost the hook" in p for p in found), found


def test_on_main_and_off_a_port_no_hook_is_judged():
    assert problems([], ported=False) == []
    assert problems([], ported=False, on_main=True) == []
    assert problems([ROW], main=BRANCH, ported=False, on_main=True) == []        # main's own run, right after the merge of the port
    assert any("four texts" in p for p in problems([dict(ROW, why="")], ported=False, on_main=True))


def test_a_rewritten_line_with_the_same_name_is_not_lost():
    rewritten = hook("  if (StealthG(aOrigin)) return;  // STEALTH-HOOK(area/one)", function="void F(int) {")
    assert problems([], branch={"area/one": [hook(KEPT), rewritten]}) == []


def test_a_name_the_branch_has_fewer_times_is_lost():
    twice = {"area/one": [hook(GONE), hook(GONE, function="void H() {")]}
    found = problems([], main=twice, branch={"area/one": [hook(GONE)]})
    assert len(found) == 1 and "the port lost the hook" in found[0], found


@pytest.mark.parametrize("branch", [
    {"area/one": [hook(KEPT), hook(GONE, file="dom/y.cpp")]},
    {"area/one": [hook(KEPT)], "area/two": [hook(GONE)]},
])
def test_a_hook_in_another_file_or_folder_is_lost(branch):
    found = problems([], branch=branch)
    assert len(found) == 1 and "the port lost the hook" in found[0], found


@pytest.mark.parametrize("line, name", [
    ("  mozilla::StealthF(a, b);  // STEALTH-HOOK(area/one)", "StealthF"),
    ('#include "mozilla/StealthThing.h"  // STEALTH-HOOK(area/one)', "StealthThing"),
    ('    "stealth_widget.cpp",  # STEALTH-HOOK(area/one)', "stealth_widget"),
    ("  max = std::max(max, ascent);  // STEALTH-HOOK(area/one)", "max = std::max(max, ascent);"),
])
def test_the_name_of_a_hook(line, name):
    assert hook_contract.hook_name(line) == name


def test_the_check_reads_the_register_and_the_committed_hooks(tmp_path, monkeypatch):
    register = tmp_path / "lost-hooks.json"
    monkeypatch.setattr(engine, "LOST_HOOKS", register)
    monkeypatch.setattr(engine, "main_hooks_by_folder", lambda: MAIN)
    monkeypatch.setattr(engine, "port_state", lambda: (True, False))
    monkeypatch.setattr(engine.hooks_list, "committed_entries", lambda root: BRANCH)
    assert len(engine.lost_hook_problems()) == 1                                 # no register yet
    register.write_text(json.dumps([ROW]), encoding="utf-8")
    assert engine.lost_hook_problems() == []


def test_check_asks_it_against_main():
    assert "lost_hook_problems()" in inspect.getsource(engine.check).split("if against_main:")[1]
