"""hook-04, rules C22 and C23: a behaviour hook names the GitHub run where its test is red without it; the list of those of
before only shrinks."""
import json

import pytest

import hook_contract
import hooks_list

GUARD = "if (StealthF()) return;"
CALL = "StealthF();"


def a_series(tmp_path, line, **fields):
    """A series of one folder with one hook `line`, its HOOKS.json entry carrying `fields`."""
    (tmp_path / "SERIES").write_text("area/one\n", encoding="utf-8")
    folder = tmp_path / "area" / "one"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "hooks.patch").write_bytes(("diff --git a/dom/x.cpp b/dom/x.cpp\n--- a/dom/x.cpp\n+++ b/dom/x.cpp\n@@ -1,2 +1,3 @@ void F() {\n"
                                          " void F() {\n+  %s // STEALTH-HOOK(area/one)\n }\n" % line).encode("utf-8"))
    (folder / "HOOKS.json").write_text(json.dumps([dict(hooks_list.generated(tmp_path, "area/one")[0], **fields)]), encoding="utf-8")
    return hook_contract.proof_violations(tmp_path)


def test_a_new_behaviour_hook_without_red_on_old_is_red(tmp_path):
    found = a_series(tmp_path, GUARD)
    assert [v.rule for v in found] == ["C22"]
    problems = hook_contract.debt_problems(found, [], [])
    assert len(problems) == 1 and "red_on_old" in str(problems[0])


def test_the_debt_of_before_passes_and_cannot_grow_against_main(tmp_path):
    found = a_series(tmp_path, GUARD)
    debt = [hook_contract.entry_of(v) for v in found]
    assert hook_contract.debt_problems(found, debt, debt) == []
    other = [{"key": "C22|area/two|dom/y.cpp|void G()|0", "rule": "C22", "folder": "area/two", "file": "dom/y.cpp", "text": "t"}]
    assert any("main's list does not have" in str(p) for p in hook_contract.debt_problems(found, debt, other))


def test_a_run_id_or_url_is_the_proof(tmp_path):
    assert a_series(tmp_path, GUARD, red_on_old="51410079389") == []
    assert a_series(tmp_path, GUARD, red_on_old="https://github.com/o/r/actions/runs/51410079389/job/7") == []


def test_words_are_not_a_proof_and_are_never_debt(tmp_path):
    found = a_series(tmp_path, GUARD, red_on_old="seen red")
    assert [v.rule for v in found] == ["C23"]
    assert hook_contract.update_debt([], found, init=True) == []


def test_a_notice_needs_none(tmp_path):
    assert a_series(tmp_path, CALL) == []


# tools/hook-debt-rekeys.json (hook-03): a port leaves an entry of the debt with another key, and a row gives it main's place.
def a_v(function="void F(int a) {", file="dom/x.cpp", folder="area/one", line="StealthF();", rule="C22"):
    return hook_contract.Violation(rule, folder, file, function, line, hook_contract._key(rule, folder, file, function, line))


OLD = a_v("void F() {")          # main's entry, before the port
NEW = a_v()                      # the same hook after Mozilla changed the signature of its function
ROW = {"old": OLD.key, "new": NEW.key, "why": "Mozilla changed the signature"}
MAIN = [hook_contract.entry_of(OLD)]


def problems(rows, violations=(NEW,), debt=(NEW,), main=MAIN, ported=True, on_main=False):
    return [str(p) for p in hook_contract.debt_problems(list(violations), [hook_contract.entry_of(v) for v in debt], list(main), rows, ported,
                                                        on_main)]


def test_a_row_lets_the_key_a_port_left_into_the_debt():
    assert problems([ROW]) == []
    assert any("main's list does not have" in p for p in problems([]))            # without the row the debt has grown


@pytest.mark.parametrize("rows, kwargs, said", [
    ([ROW], {"ported": False}, "same Mozilla tag"),
    ([ROW], {"violations": (OLD, NEW), "debt": (OLD, NEW)}, "old key still occurs"),
    ([ROW], {"violations": (), "debt": ()}, "new key does not occur"),
    ([ROW], {"debt": ()}, "new key does not occur"),
    ([ROW, ROW], {}, "another row names"),
    ([dict(ROW, why=" ")], {}, "three texts"),
    ([dict(ROW, new=a_v(file="dom/y.cpp").key)], {}, "one folder and one file"),
    ([dict(ROW, new=a_v(folder="area/two").key)], {}, "one folder and one file"),
    ([dict(ROW, old=a_v(rule="C2").key, new=a_v(rule="C2").key)], {}, "of rule C22"),
])
def test_a_row_that_gives_no_place_is_red(rows, kwargs, said):
    found = problems(rows, **kwargs)
    assert any("hook-debt-rekeys.json" in p and said in p for p in found), found


def test_a_row_whose_old_key_main_does_not_list_is_red_and_hook_debt_drops_it():
    merged = [hook_contract.entry_of(NEW)]          # main after the merge
    assert any("does not have its old key" in p for p in problems([ROW], main=merged))
    assert problems([ROW], main=merged, ported=False, on_main=True) == []        # main's own run, right after the merge
    assert hook_contract.apply_rekeys([ROW], merged, [NEW], merged) == (merged, [])
    # a row main never had a key of is red everywhere, main's own commit included
    other = dict(ROW, new=a_v("void F(long a) {").key)
    assert any("does not have its old key" in p for p in problems([other], main=merged, on_main=True))


def test_hook_debt_puts_in_the_new_key_of_a_row_and_nothing_else():
    entries, left = hook_contract.apply_rekeys([ROW], [], [NEW], MAIN)
    assert entries == [hook_contract.entry_of(NEW)] and left == [ROW]
    assert hook_contract.apply_rekeys([ROW], [], [], MAIN) == ([], [ROW])                        # the new one does not occur
    assert hook_contract.apply_rekeys([ROW], [], [OLD, NEW], MAIN) == ([], [ROW])                # the old one still does
    assert hook_contract.apply_rekeys([dict(ROW, why="")], [], [NEW], MAIN)[0] == []             # a row with no reason
