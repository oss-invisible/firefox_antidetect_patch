#!/usr/bin/env python3
"""release_packages.py: the drive of a published engine installs the core and the wrapper that carry it, from the index or from the lines' signed files.

No network: the index and `gh` are doubles; the wheels are zips made here (zip_fixture)."""
from __future__ import annotations

import hashlib
import json
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import release_packages as rp  # noqa: E402
from zip_fixture import zipped  # noqa: E402

SEAL = b'{"tag": "firefox-81"}\n'
CORE_SHA, WRAPPER_SHA = "c" * 40, "a" * 40


def wheel(name: str, version: str, requires=(), seal=None) -> bytes:
    metadata = "Metadata-Version: 2.1\nName: %s\nVersion: %s\n%s\nbody\n" % (name, version, "".join("Requires-Dist: %s\n" % r for r in requires))
    members = {"%s-%s.dist-info/METADATA" % (name, version): metadata.encode()}
    if seal is not None:
        members["invisible_core/seal.json"] = seal
    return zipped(members)


def files(core="81.3.0", wrapper="81.2.0", pin=None, seal=SEAL) -> dict:
    return {"invisible_core-%s-py3-none-any.whl" % core: wheel("invisible_core", core, seal=seal),
            "invisible_playwright-%s-py3-none-any.whl" % wrapper: wheel("invisible_playwright", wrapper, ["invisible-core==%s" % (pin or core), "playwright==1.61.0"])}


def index(published: dict, requires: str, broken: str = ""):
    """A fetch over an index that holds `published` ({(project, version): file name}); the file of `broken` answers other bytes than its digest."""
    all_files = files()

    def fetch(url: str) -> bytes:
        parts = url.split("/")
        if url == "%s/%s/json" % (rp.INDEX, rp.WRAPPER):
            return json.dumps({"releases": {v: [{"yanked": False}] for p, v in published if p == rp.WRAPPER}}).encode()
        if url.startswith(rp.INDEX):
            project, version = parts[-3], parts[-2]
            name = published[(project, version)]
            data = all_files[name]
            return json.dumps({"info": {"requires_dist": [requires] if project == rp.WRAPPER else []},
                               "urls": [{"filename": name, "url": "https://files/" + name, "yanked": False, "digests": {"sha256": hashlib.sha256(data).hexdigest()}}]}).encode()
        name = url.rsplit("/", 1)[1]
        return b"other bytes" if name == broken else all_files[name]
    return fetch


def fake_gh(calls: list, run: str = "7"):
    def gh(*args):
        calls.append(args)
        if args[0] == "api" and "/runs?" in args[1]:
            return run
        if args[:2] == ("run", "download"):
            into = Path(args[args.index("--dir") + 1])
            into.mkdir(parents=True, exist_ok=True)
            core = "core" in args[args.index("--repo") + 1]
            for name, data in files().items():
                if name.startswith("invisible_core-" if core else "invisible_playwright-"):
                    (into / name).write_bytes(data)
            (into / "a.tar.gz").write_bytes(b"sdist")
            return ""
        return "tree-of-" + args[1].rsplit("/", 1)[1][:4]
    return gh


def refuses(call) -> str:
    try:
        call()
    except rp.Refused as error:
        return str(error)
    return ""


def cases() -> list:
    out = []

    def add(name, ok):
        out.append((name, bool(ok)))

    add("packages: firefox-<N> gives the number, anything else is refused", rp.engine_number("firefox-81") == 81 and all(refuses(lambda t=t: rp.engine_number(t)) for t in ("firefox-", "v81", "firefox-81-rc1")))
    listing = {"releases": {"81.9.0": [{}], "81.10.0": [{}], "81.11.0": [{"yanked": True}], "81.12.0rc1": [{}], "80.99.0": [{}], "810.0.0": [{}], "81.13.0": []}}
    add("packages: the newest final version of this engine that is not yanked, numbers compared as numbers", rp.newest_of_engine(listing, 81) == "81.10.0" and rp.newest_of_engine(listing, 82) is None)
    add("packages: the wrapper's one exact pin of the core; none or two are refused",
        rp.core_pin(["playwright==1", "invisible-core==81.3.0"]) == "81.3.0" and refuses(lambda: rp.core_pin(["playwright==1"]))
        and refuses(lambda: rp.core_pin(["invisible-core==1.0.0", "invisible_core==2.0.0"])))

    published = {(rp.WRAPPER, "81.2.0"): "invisible_playwright-81.2.0-py3-none-any.whl", (rp.CORE, "81.3.0"): "invisible_core-81.3.0-py3-none-any.whl"}
    with tempfile.TemporaryDirectory() as raw:
        tmp, calls = Path(raw), []
        got = rp.find("firefox-81", CORE_SHA, WRAPPER_SHA, tmp, index(published, "invisible-core==81.3.0"), fake_gh(calls))
        add("packages: what the index holds is taken from the index, at the wrapper's pin, without reading a line",
            got == {"source": "index", "core_ref": "v81.3.0", "wrapper_ref": "v81.2.0"} and not calls and sorted(p.name for p in (tmp / "wheels").iterdir()) == sorted(published.values()))
        add("packages: the two wheels of the index pass the check against the release's seal", rp.check("firefox-81", SEAL, tmp) == ("81.3.0", "81.2.0"))
    with tempfile.TemporaryDirectory() as raw:
        said = refuses(lambda: rp.find("firefox-81", "", "", Path(raw), index(published, "invisible-core==81.3.0", broken="invisible_core-81.3.0-py3-none-any.whl"), fake_gh([])))
        add("packages: a wheel that is not the index's sha256 is refused", "sha256" in said)

    with tempfile.TemporaryDirectory() as raw:
        tmp, calls = Path(raw), []
        got = rp.find("firefox-81", CORE_SHA, WRAPPER_SHA, tmp, index({}, ""), fake_gh(calls))
        add("packages: before the index has them they are the files of the lines' green runs at the two commits, with the tree of each",
            got == {"source": "lines", "core_ref": CORE_SHA, "wrapper_ref": WRAPPER_SHA, "core_tree": "tree-of-cccc", "wrapper_tree": "tree-of-aaaa"}
            and len(list((tmp / "wheels").glob("*.whl"))) == 2 and (tmp / "core" / "a.tar.gz").is_file()
            and any("oss-invisible/core/actions/workflows/ci.yml/runs?head_sha=%s&status=success" % CORE_SHA in a[1] for a in calls if a[0] == "api")
            and any("oss-invisible/playwright/actions/workflows/tests.yml/runs?head_sha=%s&status=success" % WRAPPER_SHA in a[1] for a in calls if a[0] == "api"))
    with tempfile.TemporaryDirectory() as raw:
        calls = []
        rp.find("firefox-81", CORE_SHA, WRAPPER_SHA, Path(raw), index({}, ""), fake_gh(calls, run="31\n30"))
        add("packages: of the green runs of a line at its commit the newest is the one downloaded", [a[2] for a in calls if a[:2] == ("run", "download")] == ["31", "31"])
    with tempfile.TemporaryDirectory() as raw:
        add("packages: not on the index and no commits of the lines is red, and says so", "core_sha and wrapper_sha" in refuses(lambda: rp.find("firefox-81", "", "", Path(raw), index({}, ""), fake_gh([]))))
    with tempfile.TemporaryDirectory() as raw:
        add("packages: a line with no green run at its commit is red", "no green run" in refuses(lambda: rp.find("firefox-81", CORE_SHA, WRAPPER_SHA, Path(raw), index({}, ""), fake_gh([], run=""))))

    for label, made, needle in (("a core with another seal", files(seal=b'{"tag": "firefox-80"}\n'), "seal.json"),
                                ("a wrapper that pins another core", files(pin="81.4.0"), "requires"),
                                ("a package whose number is not the engine's", files(wrapper="80.2.0"), "number")):
        with tempfile.TemporaryDirectory() as raw:
            (Path(raw) / "wheels").mkdir()
            for name, data in made.items():
                (Path(raw) / "wheels" / name).write_bytes(data)
            add("packages: %s is refused" % label, needle in refuses(lambda: rp.check("firefox-81", SEAL, Path(raw))))
    return out


def test_release_packages():
    bad = [name for name, ok in cases() if not ok]
    assert not bad, bad


def main() -> int:
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
    return 0 if all(ok for _, ok in found) else 1


if __name__ == "__main__":
    sys.exit(main())
