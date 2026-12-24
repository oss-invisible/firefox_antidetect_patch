# fingerprint/screen-window/screen

Category: spoof
Prefs: zoom.stealth.screen.color_depth, zoom.stealth.screen.device_width, zoom.stealth.screen.device_height, zoom.stealth.screen.avail_device_width, zoom.stealth.screen.avail_device_height, layout.css.devPixelsPerPx
Test: gtest `StealthDeclaredScreen.*` (widget/tests/gtest/TestStealthDeclaredScreen.cpp: the engine off keeps Mozilla's screens, the primary screen is the declared one, the window.open clamp reads the declared work area, the device screen over the scale is the CSS screen, a non-positive scale keeps Mozilla's, the refresh does nothing with the engine off); wrapper:tests/test_fingerprint_surface.py::test_a_declared_screen_that_no_runner_has_is_what_the_page_reads and wrapper:tests/test_css_media_reads_the_declared_screen_and_pointer_e2e.py::test_the_device_size_media_queries_read_the_declared_screen (a page reads the declared screen; red without the hooks in the platform screen helpers and the refresh); gtest `StealthWholeMillisecondDelay.*` (widget/tests/gtest/TestStealthWholeMillisecondDelay.cpp: a delay with a fraction is rounded up to a whole millisecond, a whole one stays, a delay in the past is zero); wrapper:tests/test_the_frames_of_request_animation_frame_keep_the_declared_rhythm_e2e.py::test_the_median_frame_interval_is_one_declared_period (the frames of requestAnimationFrame keep the declared period; red without the software vsync hook)

## What it does

The list of screens Firefox reads is the declared screen: one `Screen` built from the declared screen rectangle and work area in device pixels, the declared colour depth and the declared CSS scale. Everything that reads `ScreenManager` gets it: `screen.width`, `height`, `availWidth`, `availHeight`, `colorDepth`, `pixelDepth`, the device media queries, the clamp of `window.open`, maximize and centring. The unit between a desktop pixel and a device pixel is declared as 1, as ScreenHelperWin gives at every DPI.

`widget/StealthDeclaredScreen.cpp` holds the logic. With the engine off, or with a screen, work area, scale or depth missing, the list is Mozilla's. The platform helper builds its first list before the user prefs exist, so `StealthRefreshScreensFromDeclaration()` asks it for the list again right after they are read; the call is in `gfx::StealthOnUserPrefsRead` (platform/declaration-gate), which `toolkit/xre/nsAppRunner.cpp` calls.

The software vsync (the frame clock where no hardware vsync drives it) asks its message loop for the next frame in whole milliseconds, and the loop truncates a fraction: `gfx/thebes/StealthWholeMillisecondDelay.h` rounds the delay up, so a frame never starts before its point on the grid.

`gfx/thebes/StealthDeclaredScreenValues.{h,cpp}` reads the declared rectangles and depth for the rest of our code: the media queries, the window geometry and the gate.

## Hooks in Mozilla files

- `widget/windows/ScreenHelperWin.cpp`: include of `StealthDeclaredScreen.h`, and the argument of `ScreenManager::Refresh` wrapped in `StealthDeclaredScreens(...)`.
- `widget/gtk/ScreenHelperGTK.cpp`: the same two, at the refresh after a monitor change.
- `widget/moz.build`: `EXPORTS.mozilla.widget` and `SOURCES` of `StealthDeclaredScreen.*`; `widget/tests/gtest/moz.build`: the gtest.

`widget/headless/` and `dom/base/nsScreen.cpp` carry no hook of this folder.

## Mozilla copies

`headlessscreenhelper-ctor`: `StealthDeclaredScreens` builds its `Screen` as `HeadlessScreenHelper`'s constructor does, with declared inputs. Mozilla's constructor reads its own rectangle and cannot be called with ours.

## Native headless

A native headless launch (`-headless`), which the wrapper does not use, is not refreshed: its screen is Mozilla's headless one.
