#!/usr/bin/env bash
# Builds the second CD of the VM, which has no network: an embeddable CPython, the published wrapper with its dependencies for
# Windows, and the published engine. Everything is fetched by the runner; the VM only unpacks it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=${WIN10_WORK:-/mnt/win10}
cd="$work/packages"
mkdir -p "$cd" "$work/site77"
curl --fail --location --silent --show-error --retry 3 -o "$cd/python.zip" https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip
pip install --quiet --target "$work/site77" --platform win_amd64 --python-version 3.12 --implementation cp --only-binary=:all: invisible-playwright==77.65.2
ls "$work/site77" | grep -i dist-info
(cd "$work/site77" && zip -q -r "$cd/site77.zip" .)
gh release download firefox-77 --repo "$GITHUB_REPOSITORY" --pattern firefox-159.0-stealth-win-x86_64.zip --output "$cd/engine77.zip"
cp "$here/probe.py" "$cd/"
sha256sum "$cd"/*.zip
genisoimage -quiet -J -r -V PACKAGES -o "$work/packages.iso" "$cd"
