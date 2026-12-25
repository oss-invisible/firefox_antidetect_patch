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
code, out, err = go("StealthCoalescing.*", ["--gtest_list_tests"])
names = [l.strip() for l in out.splitlines() if l.startswith("  ")]
print("LIST", code, names, flush=True)
code, out, err = go("StealthCoalescing.*")
print("WHOLE", code); print(out[-6000:]); print("STDERR", err[-6000:], flush=True)
for n in names:
    code, out, err = go("StealthCoalescing." + n)
    print("ONE", n, code, flush=True)
    if code != 0:
        print(out[-2500:]); print("STDERR", err[-3500:], flush=True)
code, out, err = go("StealthConnectTarget.AProxiedConnectionOnADeclaredRoadKeepsNoEchConfiguration")
print("CONTROL", code, flush=True)
