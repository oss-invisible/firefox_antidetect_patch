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
        assert (base, target) == ("BASE", LISTED["tag"])
        by_hand_out.extend(found)

    assert port_dry.run(tmp_path, tmp_path / "source", "BASE", port) == code


def test_write_puts_the_folders_found_in_the_file(tmp_path, monkeypatch):
    (tmp_path / "tools").mkdir()
    (tmp_path / port_dry.NEXT_TAG).write_text(port_dry.render(LISTED), encoding="utf-8")
    monkeypatch.setattr(port_dry, "prepare", lambda *a, **k: None)
    monkeypatch.setattr(port_dry, "main_file", lambda root: None)
    port = lambda source, base, target, branch, fresh, by_hand_out: by_hand_out.extend(["area/two", "area/one"])
    assert port_dry.run(tmp_path, tmp_path / "source", "BASE", port, write=True) == 0
    assert port_dry.load(tmp_path)["folders"] == ["area/one", "area/two"]


def test_the_file_of_the_series_pins_a_tag_and_a_commit():
    data = port_dry.load(ROOT)
    assert re.fullmatch(r"FIREFOX_\w+_RELEASE", data["tag"]) and re.fullmatch(r"[0-9a-f]{40}", data["commit"])
    assert data["folders"] == sorted(set(data["folders"]))
    assert all((ROOT / folder / "hooks.patch").is_file() for folder in data["folders"])
