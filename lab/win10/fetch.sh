#!/usr/bin/env bash
# Downloads the evaluation ISO from Microsoft's server and holds it to the digest of image.sha256 once that file names one.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
url=https://software-download.microsoft.com/download/pr/19044.1288.211006-0501.21h2_release_svc_refresh_CLIENT_LTSC_EVAL_x64FRE_en-us.iso
work=${WIN10_WORK:-/mnt/win10}
sudo mkdir -p "$work" && sudo chown "$(id -u)" "$work"
started=$(date +%s)
curl --fail --location --silent --show-error --retry 3 -o "$work/win10.iso" "$url"
echo "download: $(($(date +%s) - started)) s, $(stat -c %s "$work/win10.iso") bytes"
got=$(sha256sum "$work/win10.iso" | cut -d' ' -f1)
echo "sha256: $got"
want=$(tr -d ' \r\n' < "$here/image.sha256" 2>/dev/null || true)
if [ -n "$want" ] && [ "$got" != "$want" ]; then
  echo "::error::the image is not the one of image.sha256 ($want)"; exit 1
fi
