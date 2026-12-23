"""Every name a FEATURE.md puts between backticks and that is ours is in the series.

A FEATURE.md is edited by hand, so a rename in the source leaves its text pointing at a function or a file that is gone, and a port
reads it as the map of what to redo. `engine.py check` reads each backticked span of each FEATURE.md and takes two kinds of name from it:
  * a symbol of ours: a word with `Stealth` in it (`StealthDeclaredFrameMargin`, `mStealthBundleOnly`);
  * a file of ours: a path or a name ending in .cpp, .h, .rs, .js or .mjs whose name holds `Stealth` (`widget/StealthDeclaredFrame.{h,cpp}`).
It must exist in what the series carries: the files under `*/src/` and the lines a hooks.patch adds (for a file, also the path a hooks.patch
changes). A name followed by `*` is a family (`StealthWindowGeometry.*` is read as `StealthWindowGeometry`, `Stealth*` as nothing).

Not checked: a name of Mozilla's (no `Stealth` in it). `check` has no source tree to look in, and a list of Mozilla's names copied here
would go stale at every port.
"""
import re
from pathlib import Path

from failure import fail

RULE = "repo-08-no-unread-file-no-outside-reference"
SPAN = re.compile(r"`([^`\n]+)`")
FILE = re.compile(r"(?<![\w./{},-])((?:[\w.-]+/)*[\w.-]+?\.(?:\{[\w,]+\}|cpp|mjs|js|h|rs))(?![\w{])")
SYMBOL = re.compile(r"(?<![\w-])(?:\w*Stealth\w+|\w+Stealth)(?![\w*])")
WORD = re.compile(r"\w+")          # one linear pass: a pattern with Stealth in the middle backtracks on the long runs of a data file
EXPORTED = ("mozilla/", "ipc/", "../", "./")
EXTENSIONS = {"cpp", "h", "rs", "js", "mjs"}


def expand(path: str) -> list:
    """`a/B.{h,cpp}` -> [a/B.h, a/B.cpp]; a path without braces is itself."""
    m = re.search(r"\{([\w,]+)\}", path)
    if not m:
        return [path]
    return [path[:m.start()] + part + path[m.end():] for part in m.group(1).split(",")]


def ours(text: str) -> list:
    """The words of `text` with `Stealth` in them."""
    return [word for word in WORD.findall(text) if "Stealth" in word]


def carried(root: Path, folders: list) -> tuple:
    """(paths of the files the series carries or changes, the Stealth words of their names, their text and the lines a patch adds)."""
    paths, words = set(), set()
    for folder in folders:
        src = Path(root) / folder / "src"
        for p in src.rglob("*") if src.is_dir() else []:
            if p.is_file() and "__pycache__" not in p.parts:
                paths.add(p.relative_to(src).as_posix())
                words.update(ours(p.read_bytes().decode("utf-8", "replace")))
        patch = Path(root) / folder / "hooks.patch"
        if patch.is_file():
            for line in patch.read_bytes().decode("utf-8", "replace").split("\n"):
                if line.startswith("+++ b/"):
                    paths.add(line[6:].strip())
                elif line.startswith("+"):
                    words.update(ours(line))
    for path in paths:
        words.update(ours(path))
    return paths, words


def missing(text: str, paths: set, words: set):
    """(line number, name) of every name of ours in the backticks of `text` that the series does not carry."""
    for number, line in enumerate(text.split("\n"), 1):
        for span in SPAN.findall(line):
            for m in FILE.finditer(span):
                for path in expand(m.group(1)):
                    name = path.rsplit("/", 1)[-1]
                    if path.startswith(EXPORTED):       # the name an #include writes (EXPORTS), not the place of the file
                        path = name
                    if "Stealth" in name and name.rsplit(".", 1)[-1] in EXTENSIONS and not any(p == path or p.endswith("/" + path) for p in paths):
                        yield number, path
            for symbol in SYMBOL.findall(FILE.sub(" ", span)):
                if symbol not in words:
                    yield number, symbol


def problems(root: Path, folders: list) -> list:
    """The FAILs for every FEATURE.md of the folders of the series."""
    paths, words = carried(root, folders)
    out = []
    for folder in folders:
        doc = Path(root) / folder / "FEATURE.md"
        if not doc.is_file():
            continue
        for number, name in missing(doc.read_text(encoding="utf-8"), paths, words):
            out.append(fail("%s/FEATURE.md:%d" % (folder, number), "it names `%s`, and no file or added line of the series has it" % name,
                            "write the name the source has now (look in the folder's src/ and hooks.patch), or remove the sentence about code that is gone", RULE))
    return out
