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
# The candidate engine, when engine78.run names its run of release.yml: the archive of the Windows leg, with the core and the wrapper
# that run paired with it (its release-plan artifact). It has no release seal yet, so the guest seals it, as the gate does.
run=$(tr -d ' \r\n' < "$here/engine78.run" 2>/dev/null || true)
if [ -n "$run" ]; then
  gh run download "$run" --repo "$GITHUB_REPOSITORY" --name release-plan --dir "$work/plan"
  gh run download "$run" --repo "$GITHUB_REPOSITORY" --name asset-win-x86_64 --dir "$work/asset78"
  plan() { python3 -I -c 'import json,sys;print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$work/plan/release-plan.json" "$1"; }
  core=$(plan core_ref); wrapper=$(plan wrapper_commit); plan seal_tag > "$cd/seal78.tag"
  echo "candidate $run: core $core wrapper $wrapper seal $(cat "$cd/seal78.tag")"
  pip wheel --quiet --no-deps --wheel-dir "$work/wheels" "git+https://github.com/oss-invisible/core@$core" "git+https://github.com/oss-invisible/invisible_playwright@$wrapper"
  pip install --quiet --target "$work/site78" --platform win_amd64 --python-version 3.12 --implementation cp --only-binary=:all: "$work"/wheels/*.whl
  ls "$work/site78" | grep -i dist-info
  (cd "$work/site78" && zip -q -r "$cd/site78.zip" .)
  ls -l "$work/asset78"
  cp "$(find "$work/asset78" -name '*win-x86_64*.zip' ! -name 'symbols*' | head -1)" "$cd/engine78.zip"
fi
cp "$here/probe.py" "$cd/"
sha256sum "$cd"/*.zip
genisoimage -quiet -J -r -V PACKAGES -o "$work/packages.iso" "$cd"
