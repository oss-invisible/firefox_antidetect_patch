/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_widget_StealthFrameLogWin_h
#define mozilla_widget_StealthFrameLogWin_h

// TEMPORARY. A MOZ_LOG module, "StealthFrame", that says what a real window
// has for a frame when it is resized (the host DPI, its client and window
// rectangles, the size mode, the monitor work area), so that the next
// candidate confirms the declared frame is what the window reports. It is
// removed before the series PR: this file, StealthFrameLogWin.cpp and the two
// lines of nsWindow.cpp that name it (the include and the call in
// nsWindow::OnResize) are its whole extent, in one commit of their own.
// Included by nsWindow.cpp.

#include "Units.h"

class nsIWidget;

namespace mozilla::widget {

void StealthFrameLogResize(nsIWidget& aWidget, const LayoutDeviceIntSize& aSize,
                           bool aCustomNonClient);

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthFrameLogWin_h
