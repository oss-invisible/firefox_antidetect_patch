# fingerprint/screen-window/occlusion

Category: spoof
Prefs: zoom.stealth.widget.occlusion_tracking.enabled (declared in modules/libpref/init/StaticPrefList.yaml)
Test: wrapper:tests/test_window_occlusion_e2e.py::test_a_covered_window_stays_visible_unless_occlusion_tracking_is_enabled (Linux under Xvfb: a second window covers the first; pref false keeps `document.visibilityState` "visible"; control: pref true makes it "hidden")

## What it does

GTK/Linux only. With `zoom.stealth.widget.occlusion_tracking.enabled` false, as the core declares it, a window that is fully covered stays visible: the page does not see `hidden`, as on Windows where the same declaration turns occlusion tracking off. Without it, a second session's window makes the first one's page `hidden` (B149).

`nsWindow::OnVisibilityNotifyEvent` still calls `NotifyOcclusionState` (with UNKNOWN when the pref is false): only the condition of Mozilla's ternary is wrapped.

## Hooks in Mozilla files

Each is one line with the marker on the line.

- `widget/gtk/nsWindow.cpp`:
  - the include of `StealthOcclusion.h`, in a block of ours after Mozilla's includes (Mozilla's list does not include `StaticPrefs_zoom.h`: our header includes it);
  - wrap-expression in `nsWindow::OnVisibilityNotifyEvent`: the first line of Mozilla's ternary, `auto state = aState == GDK_VISIBILITY_FULLY_OBSCURED`, becomes `auto state = StealthOcclusionTracked(aState == GDK_VISIBILITY_FULLY_OBSCURED)`; the two following Mozilla lines (`? OcclusionState::OCCLUDED : OcclusionState::UNKNOWN;`) are untouched. The result is the `&&` of the obscured test and the pref read, with the short circuit (the pref is read only when the window is obscured), and `NotifyOcclusionState(state)` is called, which a guard that returned early would skip. The pref value goes through our function (G12);

## Our own files

- `widget/gtk/StealthOcclusion.h` (header-only): `StealthOcclusionTracked(bool aObscured)`: `aObscured && StaticPrefs::zoom_stealth_widget_occlusion_tracking_enabled()`.
