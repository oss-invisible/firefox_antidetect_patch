"""Run one gtest of a built binary under frida and print every window call, message and stack."""
import bisect, json, os, subprocess, sys, threading, time
from pathlib import Path

import frida

TEST = "StealthDeclaredFrameWin.ARealMaximizedWindowThatReachesTheWorkAreaBySizeIsKept"
root, symbols = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
funcs = []
for sym in symbols.rglob("xul*.sym"):
    with open(sym, encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("FUNC "):
                parts = line.rstrip("\n").split(" ")
                if parts[1] == "m":
                    del parts[1]
                funcs.append((int(parts[1], 16), int(parts[2], 16), " ".join(parts[4:])))
funcs.sort()
starts = [f[0] for f in funcs]
WANTED = ("nsWindow::WindowProc", "nsWindow::MakeFullScreen", "nsWindow::EnsureFullscreenMode", "nsWindow::SetSizeMode")
offsets = {}
for address, _, name in funcs:
    head = name.split("(")[0]
    for want in WANTED:
        if head.endswith(want) or head.endswith(want + "Internal"):
            offsets.setdefault(head.split()[-1], address)
print("symbols:", len(funcs), "hooked:", offsets, flush=True)


def resolve(module, offset):
    if module == "xul.dll" and funcs:
        i = bisect.bisect_right(starts, offset) - 1
        if i >= 0 and offset < starts[i] + funcs[i][1]:
            return "%s+0x%x" % (funcs[i][2].split("(")[0], offset - starts[i])
    return "%s+0x%x" % (module, offset)


binary = root / "bin"
env = dict(os.environ)
env.update(GTEST_FILTER=TEST, MOZ_XRE_DIR=str(binary), MOZ_RUN_GTEST="True", PYTHON=sys.executable,
           MOZ_GMP_PATH=os.pathsep.join(str(binary / p / "1.0") for p in ("gmp-fake", "gmp-fakeopenh264")),
           MOZ_WEBRENDER="0", MOZ_ENABLE_INC_ORIGIN_INIT="0")
(root / "gtest").mkdir(exist_ok=True)
argv = [str(binary / "firefox.exe"), "-unittest", "--gtest_death_test_style=threadsafe", "--wait-for-browser"]

plain = subprocess.run(argv, cwd=root / "gtest", env=env, capture_output=True, text=True, errors="replace", timeout=300)
print("=== plain run, exit", plain.returncode)
print("\n".join(l for l in (plain.stdout + plain.stderr).splitlines() if "TEST-" in l or "Failure" in l or "real" in l.lower())[-3000:])

device = frida.get_local_device()
sessions, gone, lock = {}, set(), threading.Lock()


def on_message(pid):
    def handle(message, data):
        with lock:
            if message["type"] != "send":
                print("script error", pid, message.get("description"), flush=True)
                return
            p = message["payload"]
            print("%d %d/%d %s" % (p["n"], pid, p["tid"], p["text"]), flush=True)
            for module, offset in p.get("stack") or []:
                print("      at", resolve(module, offset))
    return handle


def instrument(pid):
    session = device.attach(pid)
    sessions[pid] = session
    session.on("detached", lambda *a: gone.add(pid))
    session.enable_child_gating()
    script = session.create_script((Path(__file__).parent / "hooks.js").read_text(encoding="utf-8"))
    script.on("message", on_message(pid))
    script.load()
    script.exports_sync.init(offsets, DEFER)
    device.resume(pid)


def child_added(child):
    threading.Thread(target=instrument, args=(child.pid,), daemon=True).start()


def output(pid, fd, data):
    for line in data.decode("utf-8", "replace").splitlines():
        if "TEST-" in line or "Failure" in line or "gtest" in line.lower() or "real" in line.lower() or "out of fullscreen" in line:
            print("OUT", line[:300], flush=True)


device.on("child-added", child_added)
device.on("output", output)
for DEFER in (False, True):
    sessions.clear()
    gone.clear()
    print("=== traced run, release deferred:", DEFER, flush=True)
    first = device.spawn(argv, cwd=str(root / "gtest"), env=env, stdio="pipe")
    instrument(first)
    deadline = time.time() + 300
    while time.time() < deadline and not (first in gone):
        time.sleep(1)
    time.sleep(3)
    print("=== end; finished:", first in gone)
