#!/usr/bin/env python3
"""The retail Firefox reference of a run (py-deps.yml resolves it, the legs of gate.yml check it): the official build, signed, never installed.

The core's scripts/retail/firefox_build.py knows how to fetch a build of the official Firefox from archive.mozilla.org and prove it (the signed SHA256SUMS, the
sha256 of the build, the version in application.ini). This script is the three things a workflow needs around it, all of them through that module (read from a
core checkout, --core DIR) and never beside it:

    retail_ref.py key    --core DIR --version V --platform P --sums-dir D
        reads the signed SHA256SUMS of V (the only read of the archive a cache hit makes) and prints retail-firefox-<V>-<P>-<sha256 of the build it names>: the key of the
        house. A build the release does not sign, or a signature that does not verify, is "reference unavailable".
    retail_ref.py house  --core DIR --version V --platform P --work W --house H
        after `firefox_build.py fetch --work W`: copies the three downloads (SHA256SUMS, SHA256SUMS.asc and the build: installer.exe on win64, firefox.tar.xz on
        linux-x86_64, the names fetch gives them) into H. Nothing extracted goes there: the house is what was read from the archive and nothing else.
    retail_ref.py verify --core DIR --version V --platform P --house H --work W [--env NAME]
        THE ONE CHECK: firefox_build.fetch with the network replaced by the house, so the signature, the signed sha256 of the build, the extraction and the
        Firefox version of application.ini are proved again, by the same code that proved them at the archive. It prints the absolute path of the binary
        (and appends NAME=<path> to $GITHUB_ENV when --env is given). The resolver runs it on a hit and on a miss; each leg runs it on the artifact.

THE LOCALIZED BUILDS. `--locales "de ja"` (key, house, verify; space separated, empty by default) adds the official builds of those languages of the same version,
for a core whose firefox_build takes a language (`--locale`). key appends to the key the sha256 of the lines "<language> <signed sha256 of its build>", sorted, so
the order does not matter and another list is another house. house copies the three downloads of `W/localized/<language>/` (the --work of the fetch of that
language) into `H/localized/<language>/`. verify proves each of them as it proves the en-US one, into `W/localized/<language>/` (build.json and the extraction, as
firefox_build.py leaves them), and with `--localized-env NAME` appends NAME=<absolute path of W/localized> to $GITHUB_ENV once every language is proved. With no
language nothing of the core is called with a language: a core without `--locale` serves as before.

Any failure exits 1 with "reference unavailable: <why>": the step is red, there is no skip and no fallback.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import os
import posixpath
import shutil
import sys
from pathlib import Path
from typing import Any, List, Optional
from urllib.parse import unquote, urlsplit

PLATFORMS = ("win64", "linux-x86_64")
#: what `firefox_build.fetch` calls its download of the build in the work folder, by platform (the house uses the same names).
BUILD_FILES = {"win64": "installer.exe", "linux-x86_64": "firefox.tar.xz"}
SUMS, SIGNATURE = "SHA256SUMS", "SHA256SUMS.asc"
#: the folder, in the house and in a work folder, of the builds of other languages than en-US (one folder per language).
LOCALIZED = "localized"
RELEASE_KEY = ("captures", "runner", "mozilla-release-key.asc")
RELEASE_FINGERPRINT = ("captures", "runner", "mozilla-release-key.fingerprint")


class Unavailable(Exception):
    """The reference cannot be had or proved: the message is what the step prints after "reference unavailable: "."""


def load_core(core: Path) -> Any:
    """scripts/retail/firefox_build.py of the core checkout, imported from its file (no bytecode written next to it)."""
    path = Path(core) / "scripts" / "retail" / "firefox_build.py"
    if not path.is_file():
        raise Unavailable("%s is not there: the core checkout has no scripts/retail/firefox_build.py" % path)
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("firefox_build", path)
    if spec is None or spec.loader is None:
        raise Unavailable("%s cannot be imported" % path)
    module = importlib.util.module_from_spec(spec)
    sys.modules["firefox_build"] = module
    spec.loader.exec_module(module)
    return module


def core_file(core: Path, parts: tuple) -> Path:
    path = Path(core).joinpath(*parts)
    if not path.is_file():
        raise Unavailable("%s is not in the core checkout" % "/".join(parts))
    return path


def in_language(locale: Optional[str]) -> dict:
    """What a call of the core takes for a language: nothing for the en-US build, so a core without languages is called as it always was."""
    return {} if locale is None else {"locale": locale}


def languages(args: argparse.Namespace) -> List[str]:
    """The languages of --locales, sorted, each once."""
    return sorted(set(args.locales.split()))


def cmd_key(args: argparse.Namespace) -> int:
    fb = load_core(args.core)
    out = Path(args.sums_dir)
    out.mkdir(parents=True, exist_ok=True)
    release = "%s%s/" % (fb.BASE, args.version)
    sums, asc = out / SUMS, out / SIGNATURE
    for name, dest in ((SUMS, sums), (SIGNATURE, asc)):
        fb.download(fb.check_url(release + name, args.version), dest)
    fb.verify_signature(sums, asc, key=core_file(args.core, RELEASE_KEY), fingerprint=core_file(args.core, RELEASE_FINGERPRINT))
    text = sums.read_text(encoding="utf-8")
    sha, _line = fb.sums_line(text, args.version, args.platform)
    key = "retail-firefox-%s-%s-%s" % (args.version, args.platform, sha)
    signed = "".join("%s %s\n" % (name, fb.sums_line(text, args.version, args.platform, **in_language(name))[0]) for name in languages(args))
    if signed:
        key += "-%s" % hashlib.sha256(signed.encode("utf-8")).hexdigest()
    print(key)
    return 0


def copy_downloads(work: Path, house: Path, platform: str) -> None:
    """The three downloads of one fetch, from its work folder into a folder of the house."""
    house.mkdir(parents=True, exist_ok=True)
    for name in (SUMS, SIGNATURE, BUILD_FILES[platform]):
        if not (work / name).is_file():
            raise Unavailable("the fetch left no %s in %s" % (name, work))
        shutil.copyfile(work / name, house / name)


def cmd_house(args: argparse.Namespace) -> int:
    load_core(args.core)  # the core is the one that must be there: a house is made by its fetch
    work, house = Path(args.work), Path(args.house)
    copy_downloads(work, house, args.platform)
    for name in languages(args):
        copy_downloads(work / LOCALIZED / name, house / LOCALIZED / name, args.platform)
    print("house: %s" % ", ".join(sorted(p.relative_to(house).as_posix() for p in house.rglob("*") if p.is_file())))
    return 0


def house_getter(fb: Any, version: str, platform: str, house: Path, locale: Optional[str] = None):
    """The `get` of firefox_build.fetch with the network replaced by the house: each url is the file of the house that fetch downloaded it into."""
    build = posixpath.basename(fb.build_path(version, platform, **in_language(locale)))
    known = {SUMS: SUMS, SIGNATURE: SIGNATURE, build: BUILD_FILES[platform]}
    where = "" if locale is None else "%s/%s/" % (LOCALIZED, locale)

    def get(url: str, dest: Path) -> None:
        base = unquote(posixpath.basename(urlsplit(url).path))
        name = known.get(base)
        if name is None:
            raise fb.VerifyError("the house has no file for %s" % url)
        if not (house / name).is_file():
            raise fb.VerifyError("the house has no %s%s" % (where, name))
        shutil.copyfile(house / name, dest)

    return get


def proved(fb: Any, args: argparse.Namespace, house: Path, work: Path, locale: Optional[str] = None) -> Path:
    """THE ONE CHECK of one build of the house, in `work`: the path of its binary."""
    info = fb.fetch(args.version, work, get=house_getter(fb, args.version, args.platform, house, locale), platform=args.platform,
                    key=core_file(args.core, RELEASE_KEY), fingerprint=core_file(args.core, RELEASE_FINGERPRINT), **in_language(locale))
    binary = (work / info["binary"]).resolve()
    if not binary.is_file():
        raise Unavailable("%s is not there after the extraction" % binary)
    return binary


def cmd_verify(args: argparse.Namespace) -> int:
    fb = load_core(args.core)
    house, work = Path(args.house), Path(args.work)
    if not house.is_dir():
        raise Unavailable("the house %s is not there" % house)
    binary = proved(fb, args, house, work)
    names = languages(args)
    for name in names:
        proved(fb, args, house / LOCALIZED / name, work / LOCALIZED / name, name)
    print(binary)
    found = [(args.env, binary)] + ([(args.localized_env, (work / LOCALIZED).resolve())] if names else [])
    lines = "".join("%s=%s\n" % (name, path) for name, path in found if name)
    env_file = os.environ.get("GITHUB_ENV")
    if lines and env_file:
        with open(env_file, "a", encoding="utf-8") as f:
            f.write(lines)
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name, func in (("key", cmd_key), ("house", cmd_house), ("verify", cmd_verify)):
        p = sub.add_parser(name)
        p.set_defaults(func=func)
        p.add_argument("--core", type=Path, required=True, help="a checkout of oss-invisible/core with scripts/retail/ and captures/runner/")
        p.add_argument("--version", required=True)
        p.add_argument("--platform", choices=PLATFORMS, required=True)
        p.add_argument("--locales", default="", help="the languages, space separated, whose builds are resolved next to the en-US one")
        if name == "key":
            p.add_argument("--sums-dir", type=Path, required=True)
        else:
            p.add_argument("--house", type=Path, required=True)
            p.add_argument("--work", type=Path, required=True)
        if name == "verify":
            p.add_argument("--env", default="", help="append NAME=<binary> to $GITHUB_ENV")
            p.add_argument("--localized-env", default="", help="with --locales, append NAME=<work>/localized to $GITHUB_ENV")
    args = ap.parse_args(argv)
    try:
        return args.func(args)
    except Exception as exc:  # noqa: BLE001 - whatever the core's code raises is "unavailable": no skip, no fallback
        print("reference unavailable: %s" % (exc or type(exc).__name__), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
