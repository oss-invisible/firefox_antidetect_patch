# platform/windows-version

Category: platform
Prefs: none read directly (the declaration is the environment variable STEALTHFOX_WINDOWS_VERSION, "10.0.<build>.<ubr>", written by the core at launch)
Test: gtest StealthWindowsVersion (every API reads the declared version, not the machine's), gtest StealthWindowsVersion.TheGateReadsTheDeclaredVersionAsDeclared (the reader the gate uses gives Declared, the declared build and the build RtlGetVersion gives), gtest StealthWindowsVersionGrammar (the grammar, and nothing written for a malformed value; AMissingValueIsMissing, AMalformedValueIsMalformed, AVersionTheProcessDoesNotRunIsNotRunning, AVersionTheProcessRunsIsDeclared on StealthWindowsVersionStateOf; AHostBelowTheLowestDeclaredBuildIsRefused, TheOtherStatesKeepTheirRefusalOnAnyHost on StealthWindowsVersionStateOnHost; TheHostBuildIsTheKernelsNotTheDeclaration: the kernel's build is not the declared one after a write), node juggler/tests/windows_registry_answers_the_declared_version.test.mjs (the registry values answer the declaration), wrapper:tests/test_a_windows_host_below_the_declared_builds_is_refused_e2e.py (suite wrapper.e2e.host_floor, on a windows-2022 runner: the launch is refused with a stealth: line that names the declared build and the host's)

## What it does

The version of Windows that a process reads is born declared, once, in the process environment block (PEB) of every process of the browser, and every reader derives from it. Windows only.

1. `wmain` (toolkit/xre/nsWindowsWMain.cpp, textually included by the bootstrap code of firefox.exe, the plugin/content process main and xpcshell) calls `StealthDeclareWindowsVersion` as its first statement. It reads STEALTHFOX_WINDOWS_VERSION with GetEnvironmentVariableW into a fixed buffer; when the value is exactly "10.0.<build>.<ubr>" (decimal digits only, no sign, space or trailing text, build 1..65535 because the PEB field is a USHORT, ubr 0..4294967295) it writes OSMajorVersion, OSMinorVersion and OSBuildNumber of this process's PEB. Absent, empty, too long or malformed: nothing is written and the process keeps the kernel's version. No log, no other read.
2. ntdll's RtlGetVersion reads those three fields; kernelbase's GetVersionExW and kernel32's VerifyVersionInfoW go through it, so do the version helpers of Firefox (mfbt WindowsVersion.h, NSPR, nsSystemInfo, GfxInfo), the libraries that ask Windows directly and the DLLs of Windows loaded in the process. The environment is inherited, and every child process passes through wmain, so every process declares the same version. KUSER_SHARED_DATA, the kernel's read-only page, keeps the host's version; only the gate reads it (step 4), to refuse, never to declare.
3. The update build number (UBR) is not in the PEB. The registry values that carry the version (HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion: CurrentBuild and CurrentBuildNumber as REG_SZ, UBR as REG_DWORD) are read by telemetry, the experiment targeting and the update URL through `WindowsRegistry.readRegKey`. Its head asks `stealthDeclaresWindowsVersionValue` first: true only for that key and those three names (case-insensitive), with the variable well formed by the same grammar and `Services.sysinfo` build equal to the declared build (the process runs the declared version: one truth with the PEB). Then `stealthWindowsVersionValue` answers from the declaration. Every other root, key or value goes to the registry.
4. With the engine on (zoom.stealth.fpp.hw_seed > 0) the declaration is required: at the end of `StealthAssertDeclarationsComplete` (platform/declaration-gate) `StealthWindowsVersionOfThisProcess` classifies it with `StealthWindowsVersionStateOf`, the same grammar function as step 1, then with `StealthWindowsVersionStateOnHost` against the build of the kernel. Missing (no variable, or an empty one) refuses like every missing declaration; Malformed (not exactly "10.0.<build>.<ubr>", or 64 characters or more) refuses and the message says the value, or its length; NotRunning (well formed, but RtlGetVersion says this process runs another version, so wmain did not write it) refuses and the message says both versions; HostTooOld (well formed and applied, but the build of the kernel, KUSER_SHARED_DATA.NtBuildNumber, which the PEB write does not change, is below `kStealthLowestHostBuild` = 26100, the lowest build of the core's data invisible_core/_fpforge/data/windows_version.json) refuses and the message says the declared build, the host's and the lowest. Firefox chooses what it calls in Windows from the version it reads: on Windows Server 2022 (build 20348) a declared 26200 makes `MicaAvailable()` true (build 22621 or later), the first top-level window loads the Windows App SDK and the process ends with 0xE0464645; the refusal comes at the launch instead. A binary with no seed never reaches the gate and keeps the kernel's version.

## Our files

- `toolkit/xre/StealthWindowsVersion.h`: `StealthParseWindowsVersion`, `StealthDeclareWindowsVersionFrom(const wchar_t*)`, `StealthDeclareWindowsVersion()`, `StealthWindowsVersionState`, `StealthWindowsVersionStateOf(value, major, minor, build, &declaredBuild)` (pure), `kStealthLowestHostBuild`, `StealthHostKernelBuild()` (KUSER_SHARED_DATA at 0x7FFE0000, NtBuildNumber at +0x260), `StealthWindowsVersionStateOnHost(state, hostBuild)` (pure), `StealthWindowsVersionOfThisProcess()` (reads the variable, RtlGetVersion and the build of the kernel, returns a `StealthWindowsVersionReading`). Windows only, all inline (it is included into three bootstrap translation units).
- `toolkit/modules/StealthWindowsVersion.sys.mjs`: `stealthDeclaresWindowsVersionValue(aRoot, aPath, aKey)`, `stealthWindowsVersionValue(aKey)`.
- `gfx/thebes/StealthDeclarationGate.cpp`: the refusal at the end of `StealthAssertDeclarationsComplete` (includes the header with a relative include under XP_WIN).
- `toolkit/xre/test/gtest/TestStealthWindowsVersion.cpp`, `toolkit/xre/test/gtest/TestStealthWindowsVersionGrammar.cpp`: the gtests.
- `juggler/tests/windows_registry_answers_the_declared_version.test.mjs`: the node test of the registry guard.

## Hooks in Mozilla files

- `toolkit/xre/nsWindowsWMain.cpp`:
  - registration: `#include "StealthWindowsVersion.h"` in a block of ours after `#include "StealthPipeStdio.h"`.
  - notice in wmain: `StealthDeclareWindowsVersion();` as the first statement, before `SanitizeEnvironmentVariables();`.
- `toolkit/modules/WindowsRegistry.sys.mjs`:
  - registration: the import of the two functions of `StealthWindowsVersion.sys.mjs`.
  - guard in readRegKey: `if (stealthDeclaresWindowsVersionValue(aRoot, aPath, aKey)) { return stealthWindowsVersionValue(aKey); }` as the first statement.
- `toolkit/modules/moz.build`: registration of `StealthWindowsVersion.sys.mjs` in `EXTRA_JS_MODULES`.
- `toolkit/xre/test/gtest/moz.build`: registration of the two gtests, in the WINNT block.

## Not covered

- What runs before wmain (the CRT, mozglue's DllMain, the launcher blocklist, msctf) reads the host's version; none of it reaches a page.
- A host below build 26100 is refused (step 4). On a host of 26100 or later the declared builds (26100, 26200, 26300) share its system files; a capacity that only a later build has is not checked.
- GfxInfo reads its own override, MOZ_GFX_SPOOF_WINDOWS_VERSION, which the core writes from the same tuple.
- libwebrtc and the Chromium base library read the registry themselves: no reader of a page is known.
