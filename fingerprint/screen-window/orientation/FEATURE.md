# fingerprint/screen-window/orientation

Category: spoof
Prefs: zoom.stealth.fpp.hw_seed
Test: gtest `StealthTabletMode.*` and `StealthOrientationLock.*` (widget/windows/tests/gtest/TestStealthDeclaredDevice.cpp: with the engine on a machine is not in tablet mode and an orientation lock is refused, with the engine off the host answers; `StealthTabletMode.TheWindows10NotificationPathAnswersADeclaredMachineToo` covers the Windows 10 entry; it needs a Windows 11 runner). The wrapper's `tests/test_the_orientation_lock_is_refused_as_on_a_declared_machine_e2e.py` reads from a page what `screen.orientation.lock()` rejects with, against the retail record.

## What it does

No declared machine has a touch screen, so none rotates and none is in tablet mode. Both states are born where Firefox asks the host, and neither asks it when the engine is on.

- `screen.orientation.lock()` rejects with `NotSupportedError`, as on a Windows machine without a rotation sensor. In fullscreen, a first lock aborted by a second one rejects with `AbortError`, as Mozilla's code does on Windows. Linux takes the same branch of the DOM code at build time, so the refusal comes from the hal there too.
- Tablet mode is off: the window density, `tablet-mode-change` and the media queries read the declared state, never the host's. A page can read the density as `window.outerHeight - window.innerHeight`.

## Hooks in Mozilla files

`dom/base/ScreenOrientation.cpp`: registration of `StealthOrientationBranch.h`; the `#if` of `ScreenOrientation::LockInternal` reads its macro (rewritten line, reason `macro` in HOOKS.json), which also excludes `MOZ_WIDGET_GTK`, so Linux runs the code Windows runs.

`hal/windows/WindowsScreenConfiguration.cpp`: registration of `StealthOrientationLock.h`; guard, first statement of `LockScreenOrientation`: a rejected promise with `NS_ERROR_DOM_NOT_SUPPORTED_ERR`, before `GetAutoRotationState` reads the host.

`widget/windows/WindowsUIUtils.cpp`: registration of `StealthTabletMode.h`; the same guard as the first statement of `UpdateInWin10TabletMode` and `UpdateInWin11TabletMode`, the two places that ask the host for the state.

`widget/windows/tests/gtest/moz.build`: `TestStealthDeclaredDevice.cpp` and `/hal/windows` in `LOCAL_INCLUDES`.

## Known limit

A seed that declared a touch screen would need the two states declared with it; none does.
