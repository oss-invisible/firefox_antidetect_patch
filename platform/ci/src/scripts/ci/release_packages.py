#!/usr/bin/env python3
"""The core and the wrapper that carry a published engine firefox-<N>, for the drive of its files (verify-assets.yml).

A user drives the published browser with the two packages they install, so the drive installs those, never a checkout. Two places hold them:

  - the index (PyPI): the newest invisible-playwright <N>.* that is not yanked and the invisible-core it pins, each wheel checked against the index's sha256;
  - before the packages are out (the engine is published first, so the drive inside promote.yml runs before them): the files of the lines' green runs at the
    given commits (artifact `package-dist`), whose signature the next steps of the workflow verify.

    release_packages.py find  --release-tag firefox-<N> [--core-sha X --wrapper-sha Y] --dir packages --github-output FILE
    release_packages.py check --release-tag firefox-<N> --seal release/seal.json --dir packages

`find` leaves the two wheels in <dir>/wheels (and, from the lines, every file of each line in <dir>/core and <dir>/wrapper, which is what the signature covers).
`check` is red unless the core's own seal.json is the release's byte for byte, the wrapper pins exactly that core, and both numbers start with <N>.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

INDEX = "https://pypi.org/pypi"
WRAPPER = "invisible-playwright"
CORE = "invisible-core"
#: The lines: the repository and the workflow whose green run built and signed each package (as promote.yml, job `lines`).
LINES = {"core": ("oss-invisible/core", "ci.yml"), "wrapper": ("oss-invisible/playwright", "tests.yml")}
ARTIFACT = "package-dist"
ATTEMPTS = 3
SHA = re.compile(r"[0-9a-f]{40}")


class Refused(Exception):
    pass


def engine_number(release_tag: str) -> int:
    found = re.fullmatch(r"firefox-([1-9][0-9]*)", release_tag)
    if not found:
        raise Refused("'%s' is not a release tag firefox-<N>" % release_tag)
    return int(found.group(1))


def newest_of_engine(index: dict, number: int):
    """The highest final version <number>.a.b of the index's listing whose files are not all yanked, or None."""
    found = []
    for version, files in (index.get("releases") or {}).items():
        parts = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", version)
        if parts and int(parts.group(1)) == number and any(not f.get("yanked") for f in files):
            found.append((tuple(int(p) for p in parts.groups()), version))
    return max(found)[1] if found else None


def core_pin(requires: list) -> str:
    pins = [m.group(1) for r in requires or [] if (m := re.fullmatch(r"\s*invisible[-_]core\s*==\s*([0-9.]+)\s*", r))]
    if len(pins) != 1:
        raise Refused("the wrapper must require exactly one invisible-core==<version>, it requires %s" % (pins or "none"))
    return pins[0]


def read(url: str, attempts: int = ATTEMPTS, wait: float = 15.0) -> bytes:
    for attempt in range(1, attempts + 1):
        try:
            with urllib.request.urlopen(url, timeout=60) as answer:  # noqa: S310  (the index, https)
                return answer.read()
        except OSError as error:
            if attempt == attempts:
                raise Refused("%s did not answer in %d attempts: %s" % (url, attempts, error)) from error
            time.sleep(wait)
    raise AssertionError("unreachable")


def gh(*args: str) -> str:
    for attempt in range(1, ATTEMPTS + 1):
        done = subprocess.run(["gh", *args], capture_output=True, text=True, timeout=300)
        if done.returncode == 0:
            return done.stdout.strip()
        if attempt == ATTEMPTS:
            raise Refused("gh %s: %s" % (" ".join(args), done.stderr.strip()))
        time.sleep(15)
    raise AssertionError("unreachable")


def index_wheel(project: str, version: str, into: Path, fetch=read) -> None:
    """The one wheel of <project> <version>, written only if its sha256 is the one the index gives."""
    files = json.loads(fetch("%s/%s/%s/json" % (INDEX, project, version)))["urls"]
    wheels = [f for f in files if f["filename"].endswith(".whl") and not f.get("yanked")]
    if len(wheels) != 1:
        raise Refused("%s %s has %d wheels on the index, expected one" % (project, version, len(wheels)))
    data = fetch(wheels[0]["url"])
    if hashlib.sha256(data).hexdigest() != wheels[0]["digests"]["sha256"]:
        raise Refused("%s is not the file the index lists: its sha256 differs" % wheels[0]["filename"])
    (into / wheels[0]["filename"]).write_bytes(data)


def line_files(line: str, sha: str, into: Path, gh=gh) -> str:
    """The files of the line's green run at <sha>, in <into>; returns the tree of that commit (what the signed verdict names)."""
    repo, workflow = LINES[line]
    if not SHA.fullmatch(sha):
        raise Refused("'%s' is not a commit (40 hex characters) of %s" % (sha, repo))
    runs = gh("api", "repos/%s/actions/workflows/%s/runs?head_sha=%s&status=success&per_page=100" % (repo, workflow, sha), "--paginate", "--jq", ".workflow_runs[].id").split()
    if not runs:
        raise Refused("no green run of %s of %s at %s" % (workflow, repo, sha))
    gh("run", "download", runs[0], "--repo", repo, "--name", ARTIFACT, "--dir", str(into))  # the API lists the newest first
    return gh("api", "repos/%s/git/commits/%s" % (repo, sha), "--jq", ".tree.sha")


def find(release_tag: str, core_sha: str, wrapper_sha: str, folder: Path, fetch=read, gh=gh) -> dict:
    number = engine_number(release_tag)
    wheels = folder / "wheels"
    wheels.mkdir(parents=True, exist_ok=True)
    version = newest_of_engine(json.loads(fetch("%s/%s/json" % (INDEX, WRAPPER))), number)
    if version:
        core = core_pin(json.loads(fetch("%s/%s/%s/json" % (INDEX, WRAPPER, version)))["info"]["requires_dist"])
        index_wheel(WRAPPER, version, wheels, fetch)
        index_wheel(CORE, core, wheels, fetch)
        return {"source": "index", "core_ref": "v%s" % core, "wrapper_ref": "v%s" % version}
    if not (core_sha and wrapper_sha):
        raise Refused("the index has no %s %d.* yet: give core_sha and wrapper_sha, the commits of the lines that go out with %s" % (WRAPPER, number, release_tag))
    out = {"source": "lines", "core_ref": core_sha, "wrapper_ref": wrapper_sha}
    for line, sha in (("core", core_sha), ("wrapper", wrapper_sha)):
        out["%s_tree" % line] = line_files(line, sha, folder / line, gh)
        built = sorted((folder / line).glob("*.whl"))
        if len(built) != 1:
            raise Refused("the files of the line %s hold %d wheels, expected one" % (line, len(built)))
        shutil.copy(built[0], wheels / built[0].name)
    return out


def _one(folder: Path, pattern: str) -> Path:
    found = sorted(folder.glob(pattern))
    if len(found) != 1:
        raise Refused("expected one %s in %s, found %d" % (pattern, folder, len(found)))
    return found[0]


def _metadata(wheel: zipfile.ZipFile) -> tuple:
    name = [n for n in wheel.namelist() if re.fullmatch(r"[^/]+\.dist-info/METADATA", n)]
    if len(name) != 1:
        raise Refused("a wheel with no METADATA")
    head = wheel.read(name[0]).decode("utf-8").split("\n\n", 1)[0]
    fields = [line.split(": ", 1) for line in head.splitlines() if ": " in line]
    return next(v.strip() for k, v in fields if k == "Version"), [v.strip() for k, v in fields if k == "Requires-Dist"]


def check(release_tag: str, seal: bytes, folder: Path) -> tuple:
    """(core version, wrapper version) of the two wheels, red unless they are the packages of this release's engine."""
    number = engine_number(release_tag)
    with zipfile.ZipFile(_one(folder / "wheels", "invisible_core-*.whl")) as wheel:
        core, _ = _metadata(wheel)
        carried = wheel.read("invisible_core/seal.json")
    with zipfile.ZipFile(_one(folder / "wheels", "invisible_playwright-*.whl")) as wheel:
        wrapper, requires = _metadata(wheel)
    if carried != seal:
        raise Refused("invisible-core %s does not carry the seal.json of %s: it is not the core of this engine" % (core, release_tag))
    if core_pin(requires) != core:
        raise Refused("invisible-playwright %s requires invisible-core==%s, the core here is %s" % (wrapper, core_pin(requires), core))
    for name, version in ((CORE, core), (WRAPPER, wrapper)):
        if version.split(".")[0] != str(number):
            raise Refused("%s %s does not start with the number of %s" % (name, version, release_tag))
    return core, wrapper


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("command", choices=("find", "check"))
    parser.add_argument("--release-tag", required=True)
    parser.add_argument("--dir", type=Path, required=True)
    parser.add_argument("--core-sha", default="")
    parser.add_argument("--wrapper-sha", default="")
    parser.add_argument("--seal", type=Path)
    parser.add_argument("--github-output", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "find":
            out = find(args.release_tag, args.core_sha, args.wrapper_sha, args.dir)
            text = "".join("%s=%s\n" % item for item in out.items())
            print(text, end="")
            if args.github_output:
                with args.github_output.open("a", encoding="utf-8") as handle:
                    handle.write(text)
        else:
            if not args.seal:
                raise Refused("check needs --seal, the release's seal.json")
            core, wrapper = check(args.release_tag, args.seal.read_bytes(), args.dir)
            print("the packages of %s: invisible-core %s, invisible-playwright %s" % (args.release_tag, core, wrapper))
    except Refused as error:
        print("::error::%s" % error)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
