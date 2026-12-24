#!/usr/bin/env python3
"""Writes windows-font-source.json: which font files the bundle holds.

Runs on the reference Windows only, read only. A file of C:\\Windows\\Fonts is
in when Windows itself installed it: one of its hard links is in the component
store under a component signed by Microsoft. A Windows with an optional
language font package is refused, because a page there sees more fonts than on
a plain install. The FontSubstitutes of the registry are written next to the
files. Only names, sizes, sha256 and component names are written.

On a new retail, put_windows_fonts.py then puts the listed files into
browser/fonts, and gen_windows_font_prefs.py writes the font prefs.

Usage: python -I gen_windows_font_source.py
"""
from __future__ import annotations

import ctypes
import glob
import hashlib
import json
import os
import re
import winreg
from ctypes import wintypes

MICROSOFT_TOKEN = "31bf3856ad364e35"
_CURRENT_VERSION = r"SOFTWARE\Microsoft\Windows NT\CurrentVersion"


def _hard_links(path):
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.FindFirstFileNameW.restype = wintypes.HANDLE
    k.FindFirstFileNameW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD,
                                     ctypes.POINTER(wintypes.DWORD), wintypes.LPWSTR]
    k.FindNextFileNameW.argtypes = [wintypes.HANDLE,
                                    ctypes.POINTER(wintypes.DWORD), wintypes.LPWSTR]
    k.FindClose.argtypes = [wintypes.HANDLE]
    buf = ctypes.create_unicode_buffer(32768)
    size = wintypes.DWORD(len(buf))
    handle = k.FindFirstFileNameW(path, 0, ctypes.byref(size), buf)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    links = [buf.value]
    while True:
        size = wintypes.DWORD(len(buf))
        if not k.FindNextFileNameW(handle, ctypes.byref(size), buf):
            break
        links.append(buf.value)
    k.FindClose(handle)
    return links


def _components(path):
    """"<name> <version>" of the Microsoft components that hold the file."""
    out = set()
    for link in _hard_links(path):
        parts = link.split("\\")
        if len(parts) > 3 and parts[2].lower() == "winsxs":
            m = re.match(r"^(?:amd64|arm64|x86|wow64|msil)_(.+?)_([0-9a-f]{16})_([0-9.]+)_",
                         parts[3], re.I)
            if m and m.group(2).lower() == MICROSOFT_TOKEN:
                out.add("%s %s" % (m.group(1).lower(), m.group(3)))
    return sorted(out)


def _registry_values(key_path):
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, key_path) as key:
        return [winreg.EnumValue(key, i)[:2]
                for i in range(winreg.QueryInfoKey(key)[1])]


def main():
    windows = os.environ["SystemRoot"]
    optional = sorted(os.path.basename(p) for p in glob.glob(os.path.join(
        windows, "servicing", "Packages", "*LanguageFeatures-Fonts-*.mum")))
    if optional:
        raise SystemExit("optional language font packages installed, not a plain "
                         "Windows: %s" % ", ".join(optional[:3]))
    version = dict(_registry_values(_CURRENT_VERSION))
    folder = os.path.join(windows, "Fonts")
    files = []
    for name in sorted(os.listdir(folder), key=str.lower):
        if not name.lower().endswith((".ttf", ".ttc", ".otf")):
            continue
        path = os.path.join(folder, name)
        components = _components(path)
        if not components:
            print("not a Windows component, left out: %s" % name)
            continue
        with open(path, "rb") as fh:
            data = fh.read()
        files.append({"file": name, "size": len(data),
                      "sha256": hashlib.sha256(data).hexdigest(),
                      "component": components})
    substitutes = sorted(
        [list(pair) for pair in _registry_values(_CURRENT_VERSION + r"\FontSubstitutes")],
        key=lambda p: p[0].lower())
    out = {"windows": {"build": "%s.%s" % (version["CurrentBuild"], version["UBR"]),
                       "lab": version["BuildLabEx"]},
           "files": files, "substitutes": substitutes}
    target = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                          "windows-font-source.json")
    with open(target, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(out, fh, indent=1, ensure_ascii=True)
        fh.write("\n")
    print("%d files, %d substitutes -> %s" % (len(files), len(substitutes), target))


if __name__ == "__main__":
    main()
