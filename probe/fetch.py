"""Unpacks stock Firefox 159, the 79 candidate's package and the published firefox-78; writes arms.txt (name=binary) and meta.json."""
import hashlib
import json
import pathlib
import platform
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

BASE = "https://archive.mozilla.org/pub/firefox/releases/159.0/"
WIN = sys.platform == "win32"
NAME = "win64/en-US/Firefox Setup 159.0.exe" if WIN else "linux-x86_64/en-US/firefox-159.0.tar.xz"
# The sha256 the firefox-78 release publishes for its two packages (checksums.txt and seal.json of the release).
PUB78 = ("6cdb6b183928fd4bba4a2a57156bca80df29c19c2521047561b367bfd2ea6951" if WIN
         else "9072a91153571d057efb8a4a5e3795e1d4800299e1b3b88541d4bb841b061e47")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def unpack(archive, to):
    if archive.suffix == ".zip":
        zipfile.ZipFile(archive).extractall(to)
    elif archive.suffix == ".exe":
        subprocess.run(["7z", "x", "-y", "-o" + str(to), str(archive)], check=True, stdout=subprocess.DEVNULL)
    else:
        with tarfile.open(archive) as t:
            t.extractall(to)


def arm(name, archive, folder):
    unpack(archive, folder)
    exe = "firefox.exe" if WIN else "firefox"
    found = sorted((p for p in folder.rglob(exe) if p.is_file()), key=lambda p: len(p.parts))[0].resolve()
    ini = dict(l.split("=", 1) for l in (found.parent / "application.ini").read_text().splitlines() if "=" in l)
    meta = {"package": archive.name, "package_sha256": sha256(archive), "version": ini["Version"], "build_id": ini["BuildID"],
            "firefox_sha256": sha256(found), "xul_sha256": sha256(found.parent / ("xul.dll" if WIN else "libxul.so"))}
    print(name, json.dumps(meta), flush=True)
    return "%s=%s" % (name, found), meta


def cpu():
    if WIN:
        return platform.processor()
    return next(l.split(":", 1)[1].strip() for l in open("/proc/cpuinfo") if l.startswith("model name"))


root = pathlib.Path("arms").resolve()
root.mkdir()
sums = urllib.request.urlopen(BASE + "SHA256SUMS").read().decode()
want = [l.split("  ", 1)[0] for l in sums.splitlines() if l.split("  ", 1)[1] == NAME]
stock = root / ("stock.exe" if WIN else "stock.tar.xz")
with urllib.request.urlopen(BASE + NAME.replace(" ", "%20")) as r, open(stock, "wb") as f:
    shutil.copyfileobj(r, f)
assert [sha256(stock)] == want
lines, meta = [], {"cpu": cpu()}
for name, archive in [("stock", stock)] + [(n, None) for n in ("candidate79", "pub78")]:
    if archive is None:
        files = [p for p in pathlib.Path("asset-" + name).rglob("*") if p.is_file()]
        archives = [p for p in files if p.name.endswith((".zip", ".tar.gz", ".tar.xz"))]
        assert len(archives) == 1, files
        archive = archives[0]
    line, meta[name] = arm(name, archive, root / name)
    lines.append(line)
assert meta["pub78"]["package_sha256"] == PUB78, meta["pub78"]
print("cpu", meta["cpu"])
pathlib.Path("arms.txt").write_text("\n".join(lines))
pathlib.Path("meta.json").write_text(json.dumps(meta))
