"""port-09: the folders in conflict with the next release are the ones tools/next-tag.json lists."""
import json
import re

import pytest

import port_dry
from engine import ROOT

LISTED = {"tag": "FIREFOX_160_0_1_RELEASE", "commit": "0" * 40, "folders": ["area/one"]}


def test_the_listed_folders_and_no_other_pass():
    assert port_dry.differences(["area/one"], ["area/one"]) == []


@pytest.mark.parametrize("listed, found, where", [
    (["area/one"], ["area/one", "area/two"], "area/two"),
    (["area/one", "area/two"], ["area/one"], "area/two"),
])
def test_a_folder_that_starts_or_stops_conflicting_is_red(listed, found, where):
    problems = port_dry.differences(listed, found)
    assert len(problems) == 1 and where in str(problems[0])


def test_with_the_tag_of_main_the_list_only_shrinks():
    more = dict(LISTED, folders=["area/one", "area/two"])
    assert "area/two" in str(port_dry.grown(more, LISTED)[0])
    assert port_dry.grown(LISTED, more) == []
    assert port_dry.grown(more, None) == []
    assert port_dry.grown(dict(more, tag="FIREFOX_161_0_RELEASE"), LISTED) == []


@pytest.mark.parametrize("found, main, code", [
    (["area/one"], LISTED, 0),
    (["area/one", "area/two"], LISTED, 1),
    ([], LISTED, 1),
])
def test_run_is_red_when_the_port_and_the_file_differ(tmp_path, monkeypatch, found, main, code):
    (tmp_path / "tools").mkdir()
    (tmp_path / port_dry.NEXT_TAG).write_text(port_dry.render(LISTED), encoding="utf-8")
    monkeypatch.setattr(port_dry, "prepare", lambda *a, **k: None)
    monkeypatch.setattr(port_dry, "main_file", lambda root: main)

    def port(source, base, target, branch, fresh, by_hand_out):
        assert (base, target) == ("FIREFOX_159_0_RELEASE", LISTED["tag"])
        by_hand_out.extend(found)

    assert port_dry.run(tmp_path, tmp_path / "source", "FIREFOX_159_0_RELEASE", port) == code


def test_write_puts_the_folders_found_in_the_file(tmp_path, monkeypatch):
    (tmp_path / "tools").mkdir()
    (tmp_path / port_dry.NEXT_TAG).write_text(port_dry.render(LISTED), encoding="utf-8")
    monkeypatch.setattr(port_dry, "prepare", lambda *a, **k: None)
    monkeypatch.setattr(port_dry, "main_file", lambda root: None)
    port = lambda source, base, target, branch, fresh, by_hand_out: by_hand_out.extend(["area/two", "area/one"])
    assert port_dry.run(tmp_path, tmp_path / "source", "FIREFOX_159_0_RELEASE", port, write=True) == 0
    assert port_dry.load(tmp_path)["folders"] == ["area/one", "area/two"]


@pytest.mark.parametrize("base, main", [
    ("FIREFOX_159_0_RELEASE", dict(LISTED, tag="FIREFOX_161_0_RELEASE")),
    ("FIREFOX_160_0_2_RELEASE", None),
])
def test_a_tag_older_than_the_base_or_than_mains_is_red_and_writes_nothing(tmp_path, monkeypatch, base, main):
    (tmp_path / "tools").mkdir()
    (tmp_path / port_dry.NEXT_TAG).write_text(port_dry.render(LISTED), encoding="utf-8")
    monkeypatch.setattr(port_dry, "prepare", lambda *a, **k: pytest.fail("the port ran"))
    monkeypatch.setattr(port_dry, "main_file", lambda root: main)
    said = []
    assert port_dry.run(tmp_path, tmp_path / "source", base, None, write=True, say=said.append) == 1
    assert "it is older than" in said[0]
    assert port_dry.load(tmp_path) == LISTED


def test_the_same_tag_and_a_newer_one_are_not_older():
    assert port_dry.older(LISTED, "FIREFOX_160_0_1_RELEASE", LISTED) == []
    assert port_dry.older(dict(LISTED, tag="FIREFOX_161_0_RELEASE"), "FIREFOX_160_0_1_RELEASE", LISTED) == []


AT_BASE = {"tag": "FIREFOX_160_0_1_RELEASE", "commit": "a" * 40, "checked_on": "2026-12-26", "folders": []}


def run_at_the_base(tmp_path, monkeypatch, data):
    (tmp_path / "tools").mkdir()
    (tmp_path / port_dry.NEXT_TAG).write_text(port_dry.render(data), encoding="utf-8")
    monkeypatch.setattr(port_dry, "main_file", lambda root: LISTED)
    monkeypatch.setattr(port_dry, "prepare", lambda *a, **k: pytest.fail("there is nothing to port to"))
    monkeypatch.setattr(port_dry.churn, "load_committed", lambda path: None)
    monkeypatch.setattr(port_dry.churn, "recorded", lambda committed: {"FIREFOX_160_0_1_RELEASE": "a" * 40})
    said = []
    return port_dry.run(tmp_path, tmp_path / "source", "FIREFOX_160_0_1_RELEASE", None, say=said.append), said


def test_with_no_release_after_the_base_the_file_pins_the_base_and_says_since_when(tmp_path, monkeypatch):
    code, said = run_at_the_base(tmp_path, monkeypatch, AT_BASE)
    assert code == 0
    assert said == ["port-dry: no Mozilla release after FIREFOX_160_0_1_RELEASE as of 2026-12-26"]


@pytest.mark.parametrize("data, where", [
    ({key: value for key, value in AT_BASE.items() if key != "checked_on"}, "checked_on"),
    (dict(AT_BASE, checked_on="today"), "checked_on"),
    (dict(AT_BASE, checked_on="2026-13-01"), "checked_on"),
    (dict(AT_BASE, folders=["area/one"]), "folders"),
    (dict(AT_BASE, commit="b" * 40), "commit"),
])
def test_a_file_at_the_base_with_no_day_a_folder_or_another_commit_is_red(tmp_path, monkeypatch, data, where):
    code, said = run_at_the_base(tmp_path, monkeypatch, data)
    assert code == 1 and len(said) == 1 and where in said[0]


def test_the_file_of_the_series_pins_a_tag_and_a_commit():
    data = port_dry.load(ROOT)
    assert re.fullmatch(r"FIREFOX_\w+_RELEASE", data["tag"]) and re.fullmatch(r"[0-9a-f]{40}", data["commit"])
    assert data["folders"] == sorted(set(data["folders"]))
    assert all((ROOT / folder / "hooks.patch").is_file() for folder in data["folders"])
