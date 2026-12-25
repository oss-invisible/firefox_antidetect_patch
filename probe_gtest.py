import os, re, subprocess, sys
from pathlib import Path
root = Path("gtest-run").resolve(); app = str(root / "bin" / "firefox.exe")
cwd = root / "gtest"; cwd.mkdir(exist_ok=True)
b = root / "bin"
env = dict(os.environ, MOZ_XRE_DIR=str(b), MOZ_RUN_GTEST="True", PYTHON=sys.executable, MOZ_WEBRENDER="0", MOZ_ENABLE_INC_ORIGIN_INIT="0",
           MOZ_GMP_PATH=os.pathsep.join(str(b / p / "1.0") for p in ("gmp-fake", "gmp-fakeopenh264")), MOZ_CRASHREPORTER_DISABLE="1")
def go(flt, extra=(), timeout=120):
    e = dict(env, GTEST_FILTER=flt)
    try:
        p = subprocess.run([app, "-unittest", "--gtest_death_test_style=threadsafe", "--wait-for-browser", *extra], cwd=cwd, env=e, capture_output=True, text=True, errors="replace", timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as x:
        return "timeout", str(x.stdout)[-3000:], str(x.stderr)[-3000:]

def logged(flt, modules):
    logs = Path("logs").resolve(); logs.mkdir(exist_ok=True)
    for f in logs.glob("*"): f.unlink()
    env.update(MOZ_LOG=modules, MOZ_LOG_FILE=str(logs / "m-%PID.log"))
    code, out, err = go(flt)
    print("LOGGED", flt, code); print(out[-3000:]); print("STDERR", err[-3000:])
    for f in sorted(logs.glob("*")):
        t = f.read_text(errors="replace").splitlines()
        print("FILE", f.name, len(t)); print("\n".join(t[:140]))
    env.pop("MOZ_LOG"); env.pop("MOZ_LOG_FILE"); sys.stdout.flush()
for t in ("TwoSessionsNeverMeet", "TheAddressOfTheProxyIsNeverAKey", "WithNoAddressThereIsNoKey"):
    logged("StealthCoalescing." + t, "nsHostResolver:5,nsDNSService:5,TRRService:5,timestamp,sync")
import shutil
cdb = r"C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe"
e = dict(env, GTEST_FILTER="StealthCoalescing.TheAddressOfTheProxyIsNeverAKey", MOZ_DISABLE_LAUNCHER_PROCESS="1")
try:
    p = subprocess.run([cdb, "-o", "-c", "sxe av;sxd ibp;sxd epr;g;.echo FAULT;.exr -1;r;kn 40;lm m xul;q", app, "-unittest", "--gtest_death_test_style=threadsafe"], cwd=cwd, env=e, capture_output=True, text=True, errors="replace", timeout=120)
    print("CDB", p.returncode); print(p.stdout[-7000:])
except subprocess.TimeoutExpired as x:
    print("CDB timeout", str(x.stdout)[-5000:])
