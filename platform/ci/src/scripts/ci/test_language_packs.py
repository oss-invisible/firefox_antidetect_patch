#!/usr/bin/env python3
"""The package carries every language of the retail (scripts/ci/language_packs.py).

The defect: the engine had en-US alone, so a page under another declared language read English texts (validationMessage, the label of the file input,
the error page of a frame) beside its navigator.language. A retail of that language has them in it.

Trees, packs and sums are built here: no archive, no browser, no network. The retail of a language is composed by stock_parity from the pack alone,
so the judge does not agree with the mount by construction.
"""
from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import zipfile
from pathlib import Path

import language_packs
import stock_parity
from mozpack.copier import Jarrer
from mozpack.files import GeneratedFile

ROOT = Path(__file__).resolve().parents[2]
PACKAGING = ("package_linux.sh", "package_win.sh")
NEVER = "localization/en-US/locales-preview/remote-agent.ftl"

# en-US alone, as `mach stage-package` leaves it: a locale line of each system for global-platform, one manifest that registers no locale.
ENGLISH = {
    "omni.ja": {
        "chrome.manifest": b"manifest chrome/chrome.manifest\n",
        "chrome/chrome.manifest": (b"content global toolkit/content/global/ contentaccessible=yes\n"
                                   b"locale global en-US en-US/locale/en-US/global/\n"
                                   b"locale global-platform en-US en-US/locale/en-US/global-platform/unix/ os=LikeUnix os=Android\n"
                                   b"locale global-platform en-US en-US/locale/en-US/global-platform/win/ os=WINNT\n"),
        "chrome/toolkit/content/global/a.js": b"var a;\n",
        "chrome/en-US/locale/en-US/global/a.properties": b"en a",
        "chrome/en-US/locale/en-US/global-platform/unix/p.properties": b"en p",
        "localization/en-US/toolkit/x.ftl": b"en x",
        NEVER: b"never localized",
        "res/multilocale.txt": b"en-US\n",
    },
    "browser/omni.ja": {
        "chrome.manifest": b"manifest chrome/chrome.manifest\nmanifest components.manifest\n",
        "chrome/chrome.manifest": b"locale browser en-US en-US/locale/browser/\n",
        "components.manifest": b"category app-startup a b\n",
        "chrome/en-US/locale/browser/b.properties": b"en b",
        "localization/en-US/browser/y.ftl": b"en y",
    },
}


def pack_entries(ab: str) -> dict:
    """A language pack as Mozilla's: its files and, in manifest.json, the chrome packages it registers, one of them by system."""
    text = lambda what: ("%s %s" % (ab, what)).encode("ascii")
    resources = {
        "global": "chrome/%s/locale/%s/global/" % (ab, ab),
        "global-platform": {"win": "chrome/%s/locale/%s/global-platform/win/" % (ab, ab), "linux": "chrome/%s/locale/%s/global-platform/unix/" % (ab, ab)},
        "browser": "browser/chrome/%s/locale/browser/" % ab,
    }
    return {
        "manifest.json": json.dumps({"languages": {ab: {"chrome_resources": resources}}}).encode("utf-8"),
        "chrome/%s/locale/%s/global/a.properties" % (ab, ab): text("a"),
        "chrome/%s/locale/%s/global/only-in-the-pack.properties" % (ab, ab): text("extra chrome"),
        "chrome/%s/locale/%s/global-platform/unix/p.properties" % (ab, ab): text("p"),
        "localization/%s/toolkit/x.ftl" % ab: text("x"),
        "localization/%s/toolkit/only-in-the-pack.ftl" % ab: text("extra localization"),
        "browser/chrome/%s/locale/browser/b.properties" % ab: text("b"),
        "browser/localization/%s/browser/y.ftl" % ab: text("y"),
    }


def write_jar(path: Path, entries: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    jar = Jarrer(compress=False)
    for name, data in entries.items():
        jar.add(name, GeneratedFile(data), compress=True)
    jar.preload(["chrome.manifest"])
    jar.copy(str(path), skip_if_older=False)


def write_tree(root: Path, jars: dict = ENGLISH) -> Path:
    for rel, entries in jars.items():
        write_jar(root / rel, entries)
    (root / "application.ini").write_bytes(b"[App]\nID={ec8030f7-c20a-464f-9b0e-13a3a9e97384}\nVersion=162.0.2\n")
    (root / "firefox").write_bytes(b"\x7fELF" + bytes(14) + b"\x3e\x00" + bytes(44))  # x86_64
    (root / "libxul.so").write_bytes(b"an engine that serves its own branding")
    return root


def write_packs(folder: Path, languages: tuple) -> dict:
    folder.mkdir(parents=True, exist_ok=True)
    packs = {}
    for ab in languages:
        packs[ab] = folder / ("%s.xpi" % ab)
        with zipfile.ZipFile(packs[ab], "w") as z:
            for name, data in pack_entries(ab).items():
                z.writestr(name, data)
    return packs


def read_jar(path: Path) -> dict:
    return {f.filename: f.read() for f in stock_parity.open_jar(path.read_bytes(), path.name)}


def fails(call, *names) -> bool:
    try:
        call()
    except language_packs.LanguagePackError as error:
        return all(name in str(error) for name in names)
    return False


def mounted_cases(work: Path) -> list:
    tree = write_tree(work / "mounted")
    packs = write_packs(work / "packs", ("fr", "de"))
    language_packs.mount(tree, packs)
    root, browser = read_jar(tree / "omni.ja"), read_jar(tree / "browser" / "omni.ja")
    english_root, english_browser = ENGLISH["omni.ja"], ENGLISH["browser/omni.ja"]
    chrome = root["chrome/chrome.manifest"].decode("utf-8").splitlines()
    own = english_root["chrome/chrome.manifest"].decode("utf-8").splitlines()
    added = [line.replace("en-US", ab) for ab in ("de", "fr") for line in own if line.startswith("locale ")]
    again = write_tree(work / "again")
    language_packs.mount(again, packs)

    def without_a_file():
        entries = pack_entries("de")
        del entries["localization/de/toolkit/x.ftl"]
        lacking = work / "lacking.xpi"
        with zipfile.ZipFile(lacking, "w") as z:
            for name, data in entries.items():
                z.writestr(name, data)
        language_packs.mount(write_tree(work / "lacking"), {"de": lacking})

    return [
        ("the files of a language are added to both jars with the bytes of its pack",
         all(root.get(name) == pack_entries("de")[name] for name in ("chrome/de/locale/de/global/a.properties", "chrome/de/locale/de/global-platform/unix/p.properties",
                                                                   "localization/de/toolkit/x.ftl"))
         and browser.get("chrome/de/locale/browser/b.properties") == b"de b" and browser.get("localization/de/browser/y.ftl") == b"de y"
         and root.get("localization/fr/toolkit/x.ftl") == b"fr x"),
        ("a chrome file that en-US has not is left out, a localization file that en-US has not is added",
         "chrome/de/locale/de/global/only-in-the-pack.properties" not in root and root.get("localization/de/toolkit/only-in-the-pack.ftl") == b"de extra localization"),
        ("every entry of en-US keeps its bytes, but the manifests that register it and res/multilocale.txt",
         all(root[name] == data for name, data in english_root.items() if name not in ("chrome/chrome.manifest", "res/multilocale.txt"))
         and all(browser[name] == data for name, data in english_browser.items() if name != "chrome/chrome.manifest")),
        ("a manifest that registers en-US keeps its lines and registers every language after them", chrome == own + added),
        ("res/multilocale.txt names every language and en-US", root["res/multilocale.txt"] == b"de,fr,en-US\n"),
        ("the same packs make the same jars", all((tree / rel).read_bytes() == (again / rel).read_bytes() for rel in ENGLISH)),
        ("a tree already mounted is refused", fails(lambda: language_packs.mount(tree, packs), "res/multilocale.txt")),
        ("a pack without a file of en-US is refused, naming it", fails(without_a_file, "de", "localization/de") or fails(without_a_file, "x.ftl")),
        ("a tree without a jar is refused", fails(lambda: language_packs.mount(work, packs), "omni.ja")),
    ]


def judged_cases(work: Path) -> list:
    """The judge of the release on a mounted tree and on en-US alone, against the retail stock_parity composes from the same packs."""
    packs = write_packs(work / "judge-packs", ("de", "fr"))
    tree = write_tree(work / "ours")
    language_packs.mount(tree, packs)
    english = write_tree(work / "english")
    exceptions = work / "exceptions.json"
    exceptions.write_bytes(b'{"exceptions": []}')
    retail = lambda version, platform: stock_parity.Files.from_directory(write_tree(work / "retail")).with_language_packs(packs, platform)
    _, _, mounted, stale, _ = stock_parity.judge(tree, retail, exceptions)
    _, _, unmounted, _, _ = stock_parity.judge(english, retail, exceptions)
    wanted = {"registers locale %s %s" % (package, ab) for package in ("global", "global-platform", "browser") for ab in ("de", "fr")}
    registry = stock_parity.Registry(stock_parity.Files.from_directory(tree), "linux-x86_64")
    return [
        ("a mounted tree registers what the retail of each language registers: %s" % sorted(mounted), not mounted and not stale),
        ("en-US alone is refused for every package of every language", wanted <= set(unmounted)),
        ("os=LikeUnix is a line Linux reads", ("locale", "global-platform", "en-US") in registry.providers),
        ("the judge of a release compares against the retail with its languages", stock_parity.judge.__defaults__[0] is stock_parity.localized_retail_files),
    ]


def pin_cases(work: Path) -> list:
    sums = "".join("%s  win64/xpi/%s.xpi\n" % (hashlib.sha256(ab.encode()).hexdigest(), ab) for ab in ("de", "en-US", "fr", "ja-JP-mac"))
    pins = language_packs.pins_of("162.0.2", "https://example.invalid/162.0.2", sums, ["de", "en-US", "fr", "ja-JP-mac"])
    body = b"the bytes of a pack"
    wanted = {"version": "162.0.2", "url": "https://example.invalid", "sha256": {"de": hashlib.sha256(body).hexdigest()}}
    asked = []

    def get(url, dest):
        asked.append(url)
        dest.write_bytes(body)

    (work / "cache").mkdir()
    (work / "cache" / "de.xpi").write_bytes(b"something else")
    language_packs.fetch(wanted, work / "cache", get)
    once = list(asked)
    language_packs.fetch(wanted, work / "cache", get)
    repo = language_packs.load()
    version = (ROOT / "browser" / "config" / "version.txt").read_text("utf-8").strip()
    scripts = {name: (ROOT / "scripts" / "ci" / name).read_text("utf-8") for name in PACKAGING}
    order = lambda text: 0 <= text.find("stage_package.sh") < text.find("language_packs.py mount") < text.find("release_gates.py")
    return [
        ("a release is pinned by the languages of its packs, without en-US and the macOS name of Japanese", sorted(pins["sha256"]) == ["de", "fr"]),
        ("the pins of a language are the sha256 of its pack in the release", pins["sha256"]["de"] == hashlib.sha256(b"de").hexdigest()),
        ("a release and a tree that do not name the same languages are refused",
         fails(lambda: language_packs.pins_of("162.0.2", "u", sums, ["de", "fr", "it"]), "it")),
        ("a kept pack that does not match is downloaded again", once == ["https://example.invalid/de.xpi"] and (work / "cache" / "de.xpi").read_bytes() == body),
        ("a kept pack that matches is not downloaded", asked == once),
        ("a download that does not match is refused and not kept",
         fails(lambda: language_packs.fetch(wanted, work / "bad", lambda url, dest: dest.write_bytes(b"x")), "de.xpi") and not (work / "bad" / "de.xpi").exists()),
        ("packs of another version than the tree's are refused", fails(lambda: language_packs.check_version("162.0.3", wanted), "162.0.3")),
        ("an esr or a beta pins the version application.ini says", language_packs.app_version("162.0.2esr") == "162.0.2" and language_packs.app_version("163.0b4") == "163.0"),
        ("the repo pins the packs of the Firefox of the tree", language_packs.app_version(repo["version"]) == version),
        ("the repo pins every language of shipped-locales",
         set(repo["sha256"]) == set(language_packs.shipped_locales()) - set(language_packs.NOT_PACKS) and len(repo["sha256"]) > 90),
        ("every pin is a sha256", all(len(sha) == 64 and set(sha) <= set("0123456789abcdef") for sha in repo["sha256"].values())),
        ("both package scripts mount the languages between the stage and the gates", all(order(text) for text in scripts.values())),
    ]


def cases() -> list:
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        work = Path(tmp)
        return mounted_cases(work) + judged_cases(work) + pin_cases(work)


def test_the_package_carries_every_language_of_the_retail():
    bad = [name for name, ok in cases() if not ok]
    assert not bad, bad


def main() -> int:
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
    return 0 if all(ok for _, ok in found) else 1


if __name__ == "__main__":
    sys.exit(main())
