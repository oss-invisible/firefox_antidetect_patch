# fingerprint/screen-window/screen

Category: spoof
Prefs: zoom.stealth.screen.color_depth, zoom.stealth.screen.height, zoom.stealth.screen.taskbar_px, zoom.stealth.screen.width
Test: gtest `StealthDeclaredScreen.*` (widget/tests/gtest/TestStealthDeclaredScreen.cpp: the engine off and a non-positive scale keep Mozilla's screens, the primary screen is the declared screen, the window.open clamp reads the declared work area, the screen over the scale is the CSS screen, the refresh does nothing with the engine off); wrapper:tests/test_fingerprint_surface.py::test_pin_screen_width_lands_in_screen_object, wrapper:tests/test_fingerprint_surface.py::test_the_screen_color_depth_is_realistic, wrapper:tests/test_fingerprint_surface.py::test_a_declared_screen_that_no_runner_has_is_what_the_page_reads, wrapper:tests/test_fingerprint_surface.py::test_the_inner_size_of_the_top_is_synced_with_the_engine_active_and_not_without

## What it does

`screen.pixelDepth`, `screen.width`/`height` and `screen.availWidth`/`availHeight` are the values the core declares (`zoom.stealth.screen.*`), not the host's; the available height is the declared height minus `zoom.stealth.screen.taskbar_px`.

The declared screen is the screen Mozilla's own code reads. `StealthDeclaredScreens` (`widget/StealthDeclaredScreen.{h,cpp}`) answers the list a platform helper built from the host with one `Screen` made of the declared screen rectangle, work area and colour depth (`gfx::StealthDeclaredScreenDeviceRect`, `gfx::StealthDeclaredAvailDeviceRect`, `gfx::StealthDeclaredPixelDepth`, in `gfx/thebes/StealthDeclarationGate`) and the declared CSS scale (`layout.css.devPixelsPerPx`), with a contents scale of 1. `nsScreen`, `(device-width)`, the `window.open` clamp and the maximize read it through Mozilla's code. With the engine off, or a declaration that is not complete, the list is Mozilla's. The list is first built before the user prefs exist, so `StealthRefreshScreensFromDeclaration` asks the Windows or GTK helper for it again once they are read; it does nothing in a content process or in a headless run, where Mozilla's `HeadlessScreenHelper` stays.

## Hooks in Mozilla files

- `toolkit/xre/nsAppRunner.cpp`: the include of `mozilla/widget/StealthDeclaredScreen.h` (registration) and, in `XREMain::XRE_mainRun`, an anchor `mozilla::widget::StealthRefreshScreensFromDeclaration();` after the user prefs are read (`why` in HOOKS.json).
- `widget/windows/ScreenHelperWin.cpp` and `widget/gtk/ScreenHelperGTK.cpp`: the include, and `StealthDeclaredScreens(...)` around the list handed to `ScreenManager::Refresh`.
- `widget/moz.build`: `StealthDeclaredScreen.{h,cpp}`; `widget/tests/gtest/moz.build`: `TestStealthDeclaredScreen.cpp`.
