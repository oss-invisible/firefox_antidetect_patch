# fingerprint/hardware/profile

Category: spoof
Prefs: zoom.stealth.max_touch_points
Test: wrapper e2e `tests/test_hardware_values_are_declared_e2e.py::test_max_touch_points_is_the_pinned_count_while_the_engine_is_active`; core `invisible_core/tests/test_prefs.py` (the `max_touch_points` pref). The core count of `hardwareConcurrency` is the folder fingerprint/hardware/concurrency's.

## What it does

`navigator.maxTouchPoints` answers the value the core declares, in `PuppetWidget::GetMaxTouchPoints`, the widget
of a content process where Firefox reads the count of the system's digitizer: the pref
`zoom.stealth.max_touch_points` (`HardwareProfile.max_touch_points`) when the engine is on, after
`StealthAssertDeclarationsComplete()`. Everything above is Mozilla's code unchanged: `Navigator::MaxTouchPoints`,
the Responsive Design Mode override and `resistFingerprinting` treat the number as they treat the system's. The
pref defaults to -1, so a build launched without invisible_core keeps Mozilla's answer. 0 is a valid declared
value, hence the out parameter.

`navigator.hardwareConcurrency` has no hook here: the declared count is answered where it is born, by the guard in
`RuntimeService::ClampedHardwareConcurrency` (folder `fingerprint/hardware/concurrency`).

The logic is in `widget/StealthHardwareProfile.h` (header-only, one includer).

## Hooks in Mozilla files

All in `widget/PuppetWidget.cpp`:

- Registration: `#include "StealthHardwareProfile.h"`.
- Guard, first statement of `PuppetWidget::GetMaxTouchPoints`:
  `if (uint32_t touch; widget::StealthMaxTouchPoints(&touch)) return touch;`. Test:
  wrapper:tests/test_hardware_values_are_declared_e2e.py::test_max_touch_points_is_the_pinned_count_while_the_engine_is_active.
