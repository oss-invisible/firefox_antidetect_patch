#!/usr/bin/env python3
"""The official language packs of the Firefox the engine is built from, mounted into the packaged tree.

A localized retail keeps en-US beside its own language: chrome/<ab>/ and localization/<ab>/ in omni.ja and browser/omni.ja, a
`locale <package> <ab> <directory>` line wherever a manifest registers en-US, and res/multilocale.txt naming both. The engine carries every
language at once, and a page gets the one of intl.locale.requested, which the core declares. Without the files that pref cannot be honoured:
the page reads English texts (validationMessage, the file input button, the error page of a frame) beside a navigator.language that says otherwise.

The strings are the ones Mozilla ships: the win64 packs of the release (the bytes of the Windows retail, for the Linux build too), each pinned
by sha256 in language_packs.json, which `pin` writes from the release's SHA256SUMS. Nothing is built from source and nothing is optional: a pack
that cannot be had, or does not match its sha256, or has no counterpart for a file of en-US, fails the step.

    python3 scripts/ci/language_packs.py pin <version> [--candidate <build>]     after the tree has moved to a new Firefox
    python3 scripts/ci/language_packs.py mount <tree>                            on the output of `mach stage-package`
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import re
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TREE_ROOT = HERE.parent.parent
sys.path[:0] = [str(HERE), str(HERE.parent)]
import git_network  # noqa: E402
import stock_parity  # noqa: E402  (it puts mozpack on the path)

PINS = HERE / "language_packs.json"
ARCHIVE = stock_parity.ARCHIVE.rsplit("/", 1)[0]  # .../pub/firefox
# shipped-locales also names what is no pack to mount: the language the build is made in, and the name macOS gives Japanese.
NOT_PACKS = ("en-US", "ja-JP-mac")
LOCALIZED = ("chrome", "localization")
# The files of en-US that no language pack of Mozilla's holds, so no localized retail holds them in another language either.
NEVER_LOCALIZED = frozenset({
    "localization/en-US/locales-preview/remote-agent.ftl",
    "browser/localization/en-US/devtools/server/actors/webconsole/commands/experimental-commands.ftl",
})
LOCALE_LINE = re.compile(r"^(locale[ \t]+\S+[ \t]+)en-US([ \t]+)(\S+)(.*)$", re.M)
SUMS_LINE = re.compile(r"([0-9a-f]{64})  win64/xpi/([A-Za-z-]+)\.xpi")


class LanguagePackError(Exception):
    pass


# ---------------------------------------------------------------- the pins

def app_version(version: str) -> str:
    """What application.ini says for a release name: a beta or an esr carries no suffix there."""
    return re.sub(r"(esr|b\d+)$", "", version)


def shipped_locales(tree_root: Path = TREE_ROOT) -> list:
    text = (tree_root / "browser" / "locales" / "shipped-locales").read_text("utf-8")
    return [line.split()[0] for line in text.splitlines() if line.strip()]


def pins_of(version: str, base: str, sums: str, shipped: list) -> dict:
    """The pins of a release from its SHA256SUMS. The release and the tree must name the same languages."""
    found = {m[2]: m[1] for m in map(SUMS_LINE.fullmatch, sums.splitlines()) if m}
    have, want = set(found) - set(NOT_PACKS), set(shipped) - set(NOT_PACKS)
    if have != want or not want:
        raise LanguagePackError(f"the release {version} and shipped-locales do not name the same languages: only in the release "
                                f"{sorted(have - want)}, only in the tree {sorted(want - have)}")
    return {"version": version, "url": f"{base}/win64/xpi", "sha256": {ab: found[ab] for ab in sorted(want)}}


def load(path: Path = PINS) -> dict:
    return json.loads(path.read_text("utf-8"))


def check_version(version: str, pins: dict) -> None:
    if version != app_version(pins["version"]):
        raise LanguagePackError(f"the tree is Firefox {version} and {PINS.name} pins the packs of {pins['version']}: "
                                f"`python3 scripts/ci/language_packs.py pin <version>`")


# ---------------------------------------------------------------- the packs

def cache_dir(pins: dict) -> Path:
    root = os.environ.get("STEALTH_LANGUAGE_PACKS") or str(Path.home() / ".cache" / "stealth-language-packs")
    return Path(root) / pins["version"]


def download(url: str, dest: Path) -> None:
    part = dest.with_name(dest.name + ".part")
    git_network.run(["curl", "--fail", "--silent", "--show-error", "--location", "--output", str(part), url])
    part.replace(dest)


def sha256_of(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fetch(pins: dict, folder: Path, get=download) -> dict:
    """{language: path} of every pinned pack, each verified. A file of the cache that does not match is downloaded again."""
    folder.mkdir(parents=True, exist_ok=True)
    packs = {}
    for ab, want in sorted(pins["sha256"].items()):
        dest = folder / f"{ab}.xpi"
        if not dest.is_file() or sha256_of(dest) != want:
            get(f"{pins['url']}/{ab}.xpi", dest)
        if sha256_of(dest) != want:
            dest.unlink()
            raise LanguagePackError(f"{ab}.xpi of {pins['version']} does not match the sha256 {PINS.name} pins")
        packs[ab] = dest
    return packs


# ---------------------------------------------------------------- the mount

def localized_manifest(text: str, languages: list) -> str:
    """The manifest with, after its own lines, the en-US `locale` lines once more for every language."""
    english = list(LOCALE_LINE.finditer(text))
    added = [m[1] + ab + m[2] + m[3].replace("en-US", ab) + m[4] for ab in languages for m in english]
    return text.rstrip("\n") + "\n" + "\n".join(added) + "\n"


def pack_files(pack: Path, ab: str, prefix: str, english: set) -> dict:
    """{entry name in the jar of `prefix`: bytes} that the pack of `ab` adds beside the en-US entries of that jar: every file of
    localization/<ab>/, and of chrome/<ab>/ the files en-US has, which is what Mozilla packages."""
    want = {name.replace("/en-US/", f"/{ab}/"): name for name in english}
    with zipfile.ZipFile(pack) as z:
        under = tuple(f"{prefix}{top}/{ab}/" for top in LOCALIZED)
        held = {name[len(prefix):]: name for name in z.namelist() if name.startswith(under) and not name.endswith("/")}
        missing = sorted(prefix + name for target, name in want.items() if target not in held and prefix + name not in NEVER_LOCALIZED)
        if missing:
            raise LanguagePackError(f"the pack of {ab} has no counterpart for {len(missing)} files of en-US: {missing[:5]}")
        return {name: z.read(held[name]) for name in sorted(held) if name.startswith("localization/") or name in want}


def mount_jar(path: Path, prefix: str, packs: dict) -> int:
    """Rewrites one omni.ja with the languages of `packs`; the entries it had keep their bytes, their storage and their order."""
    sys.path.insert(0, str(TREE_ROOT / "toolkit" / "locales"))
    import gen_multilocale  # what writes res/multilocale.txt in a build of Mozilla's
    # The tree's own, and only here: a checkout without the tree (the series' rows) imports this module for its titles.
    from mozpack.copier import Jarrer
    from mozpack.files import GeneratedFile
    from mozpack.mozjar import JarReader
    reader = JarReader(str(path))
    entries = [(f.filename, f.read(), f.compress) for f in reader]
    names = [name for name, _, _ in entries]
    preload = names[:names.index(reader.last_preloaded) + 1] if reader.last_preloaded else []
    english = {name for name in names if name.startswith(tuple(f"{top}/en-US/" for top in LOCALIZED))}
    languages = sorted(packs)
    jar = Jarrer(compress=False)
    registered = 0
    for name, data, compress in entries:
        if name.endswith(".manifest") and LOCALE_LINE.search(data.decode("utf-8")):
            data = localized_manifest(data.decode("utf-8"), languages).encode("utf-8")
            registered += 1
        elif name == "res/multilocale.txt":
            if data.decode("utf-8").strip() != "en-US":
                raise LanguagePackError(f"{path.name}: res/multilocale.txt already names {data.decode('utf-8').strip()!r}")
            out = io.StringIO()
            gen_multilocale.main(out, *languages)
            data = out.getvalue().encode("utf-8")
        jar.add(name, GeneratedFile(data), compress=compress)
    if not registered:
        raise LanguagePackError(f"{path}: no manifest registers en-US")
    added = 0
    for ab in languages:
        for name, data in pack_files(packs[ab], ab, prefix, english).items():
            jar.add(name, GeneratedFile(data), compress=True)
            added += 1
    jar.preload(preload)
    new = path.with_name(path.name + ".new")
    jar.copy(str(new), skip_if_older=False)
    os.replace(new, path)
    return added


def mount(tree: Path, packs: dict) -> None:
    for rel, prefix in stock_parity.JARS.items():
        if not (tree / rel).is_file():
            raise LanguagePackError(f"no {rel} in {tree}")
        print(f"{rel}: {mount_jar(tree / rel, prefix, packs)} files of {len(packs)} languages added")


# ---------------------------------------------------------------- the commands

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    pin = commands.add_parser("pin")
    pin.add_argument("version")
    pin.add_argument("--candidate", type=int, help="the build of candidates/<version>-candidates, before the release is out")
    commands.add_parser("mount").add_argument("tree", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "pin":
            base = f"{ARCHIVE}/candidates/{args.version}-candidates/build{args.candidate}" if args.candidate else f"{ARCHIVE}/releases/{args.version}"
            with tempfile.TemporaryDirectory() as tmp:
                download(f"{base}/SHA256SUMS", Path(tmp) / "SHA256SUMS")
                pins = pins_of(args.version, base, (Path(tmp) / "SHA256SUMS").read_text("utf-8"), shipped_locales())
            PINS.write_bytes((json.dumps(pins, indent=1) + "\n").encode("utf-8"))
            print(f"{PINS.name}: {len(pins['sha256'])} packs of {args.version}")
        else:
            pins = load()
            check_version(stock_parity.version_of(args.tree), pins)
            mount(args.tree, fetch(pins, cache_dir(pins)))
    except LanguagePackError as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
