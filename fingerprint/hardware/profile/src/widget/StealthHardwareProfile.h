/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_widget_StealthHardwareProfile_h
#define mozilla_widget_StealthHardwareProfile_h

// The touch point count the core declares (pref zoom.stealth.max_touch_points),
// born where a content process asks its widget for it: every page and iframe
// reads it through Navigator::MaxTouchPoints, whose Responsive Design Mode and
// fingerprinting-resistance branches stay Firefox's own and apply to it.
// hardwareConcurrency is declared where the count is born, in RuntimeService
// (fingerprint/hardware/concurrency).
//
// Header-only: the one includer is PuppetWidget.cpp.

#include <cstdint>

#include "StealthDeclarationGate.h"
#include "mozilla/StaticPrefs_zoom.h"

namespace mozilla::widget {

// False when the engine is off: the caller then keeps Firefox's own path.
// The value is an out parameter because 0 is a valid declared count.
inline bool StealthMaxTouchPoints(uint32_t* aOut) {
  if (!gfx::StealthEngineActive()) {
    return false;
  }
  gfx::StealthAssertDeclarationsComplete();
  *aOut = uint32_t(StaticPrefs::zoom_stealth_max_touch_points());
  return true;
}

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthHardwareProfile_h
