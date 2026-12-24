"""Puts stock Firefox 159 and the two candidate packages side by side and prints name=binary for ratio.py."""
import hashlib
import pathlib
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

BASE = "https://archive.mozilla.org/pub/firefox/releases/159.0/"
WIN = sys.platform == "win32"
NAME = "win64/en-US/Firefox Setup 159.0.exe" if WIN else "linux-x86_64/en-US/firefox-159.0.tar.xz"


def unpack(archive, to):
    if archive.suffix == ".zip":
        zipfile.ZipFile(archive).extractall(to)
    elif archive.suffix == ".exe":
        subprocess.run(["7z", "x", "-y", "-o" + str(to), str(archive)], check=True, stdout=subprocess.DEVNULL)
    else:
        with tarfile.open(archive) as t:
            t.extractall(to)


def binary(folder):
    name = "firefox.exe" if WIN else "firefox"
    found = sorted((p for p in folder.rglob(name) if p.is_file()), key=lambda p: len(p.parts))
    ini = found[0].parent / "application.ini"
    print(folder.name, [l for l in ini.read_text().splitlines() if l.startswith(("Version=", "BuildID="))], file=sys.stderr)
    return found[0].resolve()


root = pathlib.Path("arms").resolve()
root.mkdir()
sums = urllib.request.urlopen(BASE + "SHA256SUMS").read().decode()
want = [l.split("  ", 1)[0] for l in sums.splitlines() if l.split("  ", 1)[1] == NAME]
stock = root / ("stock.exe" if WIN else "stock.tar.xz")
with urllib.request.urlopen(BASE + NAME.replace(" ", "%20")) as r, open(stock, "wb") as f:
    shutil.copyfileobj(r, f)
assert [hashlib.sha256(stock.read_bytes()).hexdigest()] == want
unpack(stock, root / "stock")
out = ["stock=%s" % binary(root / "stock")]
for arm, folder in (("candidate2", "asset-candidate2"), ("shape", "asset-shape")):
    archives = [p for p in pathlib.Path(folder).rglob("*") if p.is_file()]
    assert len(archives) == 1, archives
    unpack(archives[0], root / arm)
    out.append("%s=%s" % (arm, binary(root / arm)))
pathlib.Path("arms.txt").write_text("\n".join(out))
