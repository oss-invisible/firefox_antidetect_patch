/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_widget_StealthHeadlessScreen_h
#define mozilla_widget_StealthHeadlessScreen_h

// The headless screen is the declared screen. StealthHeadlessScreenHelper
// builds its one Screen from three values and each of them is answered here:
// the screen rectangle, the available rectangle and the CSS scale, in device
// pixels, as the core declares them (zoom.stealth.screen.device_width/
// device_height, the work area, layout.css.devPixelsPerPx). With the engine off
// no helper of ours is installed and Mozilla's HeadlessScreenHelper stays, so a
// bare binary is stock Firefox.
//
// The scale from desktop pixels to device pixels (the Screen's contents scale)
// stays 1, as Mozilla's headless screen has it: a headless widget's desktop
// pixel is its device pixel, and the declared position and size of a window are
// in device pixels, so nothing is converted between the two.

#include "Units.h"
// nsAppRunner.cpp includes this header after the X11 headers, whose `None` macro
// breaks hal::ScreenOrientation::None in Screen.h: undefined first, as Mozilla
// does where X11 and its own enums meet.
#include "X11UndefineNone.h"
#include "mozilla/widget/ScreenManager.h"

namespace mozilla::widget {

LayoutDeviceIntRect StealthHeadlessScreenRect(
    const LayoutDeviceIntRect& aMozilla);
LayoutDeviceIntRect StealthHeadlessAvailRect(
    const LayoutDeviceIntRect& aMozilla);
CSSToLayoutDeviceScale StealthHeadlessScale(
    const CSSToLayoutDeviceScale& aMozilla);

// The screen helper of the engine: the one Screen of the headless run, built
// from the declared screen rectangle it is given, the declared available
// rectangle and the declared CSS scale, then handed to ScreenManager::Refresh.
class StealthHeadlessScreenHelper final : public ScreenManager::Helper {
 public:
  explicit StealthHeadlessScreenHelper(const LayoutDeviceIntRect& aScreenRect);
  ~StealthHeadlessScreenHelper() override = default;
};

// The headless screen is first built by nsAppShell::Init, before the user
// preferences (and so the declaration) exist, and is never built again.
// Called right after they are read: installs a StealthHeadlessScreenHelper,
// which builds it again from the declaration. Nothing happens unless this is
// the parent process of a headless engine that is on with a declared screen
// (the engine off keeps Mozilla's helper). Nothing may have read the screen yet (no graphics platform, no
// content process, no window): a value read from the host's first screen would
// stay in a copy, so it is asserted.
void StealthRebuildHeadlessScreen();

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthHeadlessScreen_h
