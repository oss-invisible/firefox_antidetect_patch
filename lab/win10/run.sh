#!/usr/bin/env bash
# Installs Windows 10 unattended in a VM with no network and waits for guest.ps1 to report on the serial port and power the VM off.
# The job is green when every engine ended as the file `expect` says.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=${WIN10_WORK:-/mnt/win10}
mkdir -p "$work/answers"
cp "$here/autounattend.xml" "$here/guest.ps1" "$work/answers/"
genisoimage -quiet -J -r -V ANSWERS -o "$work/answers.iso" "$work/answers"
qemu-img create -q -f qcow2 "$work/disk.qcow2" 40G
: > "$work/serial.log"
started=$(date +%s)
qemu-system-x86_64 \
  -machine q35,accel=kvm -cpu host,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time -smp 3 -m 8G \
  -device ich9-ahci,id=ahci \
  -drive id=disk,file="$work/disk.qcow2",if=none,cache=unsafe -device ide-hd,drive=disk,bus=ahci.0 \
  -drive id=setup,file="$work/win10.iso",if=none,media=cdrom,readonly=on -device ide-cd,drive=setup,bus=ahci.1 \
  -drive id=answers,file="$work/answers.iso",if=none,media=cdrom,readonly=on -device ide-cd,drive=answers,bus=ahci.2 \
  -drive id=packages,file="$work/packages.iso",if=none,media=cdrom,readonly=on -device ide-cd,drive=packages,bus=ahci.3 \
  -boot order=c,once=d -vga std -nic none -display none \
  -serial file:"$work/serial.log" -monitor unix:"$work/monitor.sock",server,nowait &
vm=$!
# What the VM shows, as text: the only picture of an unattended setup that stops at a screen. No image of it leaves the job.
screen() {
  python3 - "$work/monitor.sock" "$work/screen.ppm" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
s.sendall(("screendump %s\n" % sys.argv[2]).encode())
time.sleep(2)
PY
  echo "--- screen at $(($(date +%s) - started)) s"
  tesseract "$work/screen.ppm" - 2>/dev/null | grep -v '^\s*$' | head -15 || true
}
limit=$((100 * 60))
next=120
while kill -0 "$vm" 2>/dev/null; do
  elapsed=$(($(date +%s) - started))
  if [ "$elapsed" -ge "$limit" ]; then
    screen || true
    kill "$vm"
    echo "::error::the VM did not power off within $limit s"
    break
  fi
  if [ "$elapsed" -ge "$next" ]; then
    screen || true
    next=$((next + 300))
  fi
  sleep 10
done
wait "$vm" || true
echo "VM ran $(($(date +%s) - started)) s; disk $(du -h "$work/disk.qcow2" | cut -f1)"
echo "--- serial"
tr -d '\r' < "$work/serial.log"
tr -d '\r' < "$work/serial.log" > "$work/serial.txt"
build=$(sed -n 's/^LAB-RESULT: done build //p' "$work/serial.txt")
[ -n "$build" ] || { echo "::error::the guest did not finish"; exit 1; }
status=0
summary="Windows read inside the VM: build $build"
while read -r engine want; do
  got=$(sed -n "s/^LAB-ENGINE $engine: //p" "$work/serial.txt")
  summary+=$'\n'"engine $engine: ${got:-missing} (expected $want)"
  [ "$got" = "$want" ] || { echo "::error::engine $engine: ${got:-missing}, expected $want"; status=1; }
done < "$here/expect"
echo "$summary"
printf '%s\n' "$summary" | sed 's/$/  /' >> "${GITHUB_STEP_SUMMARY:-/dev/null}"
exit $status
