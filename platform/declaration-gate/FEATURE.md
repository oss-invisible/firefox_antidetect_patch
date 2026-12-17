# platform/declaration-gate

Category: spoof
Prefs: zoom.stealth.gfx.feature_status (and the gate's list of required declarations in StealthDeclarationGate.cpp)
Test: gfx/thebes/gtest/TestStealthGfxFeatureStatus.cpp (StealthGfxFeatureStatus.TheMeasuredRetailDeclarationsParse, EveryBrokenRuleIsRefused, WebglOpenglGatesTheWebglPathOfThisPlatform, EveryLiveFeatureAnswersFromTheDeclaration, TheDownloadedBlocklistLeavesTheProfileAlone, NoSuggestedDriverVersionWhileDeclared, ARetiredFeatureIsRefusedAndALiveOneAnswers, TheHostIsNotProbedWhileDeclared on GTK); gtest filter StealthGfxFeatureStatus.* gfx/thebes/gtest/TestStealthScaleDeclaration.cpp (StealthScaleDeclaration.TheScaleTheDeclarationWasMadeAt, StealthScaleDeclaration.AnyOtherScaleIsAnIdentityNoMachineHas). toolkit/xre/test/gtest/TestStealthWindowsVersionGrammar.cpp (StealthWindowsVersionGrammar.AMissingValueIsMissing, AMalformedValueIsMalformed, AVersionTheProcessDoesNotRunIsNotRunning, AVersionTheProcessRunsIsDeclared: the classification the gate refuses on; AHostBelowTheLowestDeclaredBuildIsRefused, TheOtherStatesKeepTheirRefusalOnAnyHost: the refusal of a host below the lowest declared build) and toolkit/xre/test/gtest/TestStealthWindowsVersion.cpp (StealthWindowsVersion.TheGateReadsTheDeclaredVersionAsDeclared: the reader the gate calls, with the declared variable).

## What it does

The gate refuses to run the engine when a declaration it needs is missing, so
nothing is served from a compiled default or from the host
(StealthAssertDeclarationsComplete, StealthRefuse). It also holds the graphics
feature decisions: nsIGfxInfo::GetFeatureStatus answers every live feature
from zoom.stealth.gfx.feature_status, the statuses retail Firefox 159 on
Windows 11 gives the persona's real GPU, measured by invisible_core. Mozilla
decides them from the host's adapter, so a Windows VM or a GPU-less host loses
WebGL2, accelerated ANGLE and WebGPU. The parent and the RDD/utility processes
parse the declaration once and refuse when it is missing or malformed (every
live feature of widget/GfxInfoFeatureDefs.inc exactly once, a status retail
gives, the failure id retail gives); content and GPU processes answer from the
parent's cache. The downloaded blocklist is not evaluated while declared (it
writes host-derived gfx.blacklist.* prefs into the profile), gfx.blacklist.*
prefs do not outrank the declaration, and the suggested driver version is
empty. On GTK, WEBGL_OPENGL answers the declared WEBGL entry when the GL probe
succeeded: there it gates the only WebGL path, on Windows a path retail never
takes. The gate also requires the WebGL renderer and vendor strings.

On Windows the gate also requires the declaration of the version of Windows
(STEALTHFOX_WINDOWS_VERSION, "10.0.<build>.<ubr>", platform/windows-version):
with the engine on, a variable that is missing, malformed, or well formed but
not applied to this process (RtlGetVersion says another version), and a host
whose kernel (KUSER_SHARED_DATA) is older than the lowest build the core
declares (26100), refuse with a sentence that says which of the four it is, and
the version of the host never stands in for it: the build of the kernel is read
only to refuse. It is the last check of StealthAssertDeclarationsComplete,
after the scale. A binary with no seed does not reach it.

## One scale for the window geometry

The screen is declared in CSS pixels, the work area and the window frame in
device pixels, and the page reads every CSS value through
layout.css.devPixelsPerPx. StealthAssertDeclarationsComplete refuses a scale
that is not the one the declaration was made at (screen width x scale must be
the device work-area width, within one device pixel) and a missing one (-1, the
host's own). Run 41325657085 forced 1.5 over a 100% persona and read innerWidth
1920 inside an outerWidth of 1291. The DPR is pinned in the persona
(screen.dpr), never forced through the pref.

## Hooks in Mozilla files

- `widget/GfxInfoBase.cpp`: our include in a block of ours after Mozilla's (registration); `GfxInfoBase::GetFeatureStatus`, a one-line guard right after Mozilla's retired-feature check (a retired feature returns from Mozilla's check; StealthGfxDeclaredStatus answers only live features); `GetFeatureSuggestedDriverVersion` and `EvaluateDownloadedBlocklist`, guards as the first statement. Every graphics feature decision answers from the declared retail statuses (StealthGfxFeatureStatus.cpp).
- `widget/gtk/GfxInfo.cpp`: our include in a block of ours (registration); `GfxInfo::FireGLXTestProcess`, a guard as the first statement (glxtest is never spawned, which also covers the early fire in XRE_mainStartup); `GfxInfo::GetData`, an anchor guard right after `GfxInfoBase::GetData();` that fills the test type, glxtest error, adapter RAM and the display-protocol flags from StealthFillGtkGfxInfoWithoutHost, passed as the five fields (the statements above it, mInitialized and the base GetData, must still run).

## Our own files

- `gfx/2d/StealthRefuse.h`
- `gfx/thebes/StealthDeclarationGate.cpp`
- `gfx/thebes/StealthDeclarationGate.h`
- `gfx/thebes/StealthDeclarationGate.mozbuild`
- `gfx/thebes/StealthDeclaredPopup.h`
- `gfx/thebes/StealthGfxFeatureStatus.cpp`
- `gfx/thebes/StealthGfxFeatureStatus.h`
- `gfx/thebes/gtest/moz.build`
- `gfx/thebes/gtest/TestStealthGfxFeatureStatus.cpp`
