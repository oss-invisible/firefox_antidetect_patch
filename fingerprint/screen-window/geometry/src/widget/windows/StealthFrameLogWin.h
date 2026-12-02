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

#include <windows.h>

#include "Units.h"

class nsIWidget;

namespace mozilla::widget {

void StealthFrameLogResize(nsIWidget& aWidget, const LayoutDeviceIntSize& aSize,
                           bool aCustomNonClient);

// Level Debug (the gate asks StealthFrame:4), row 12 (a maximized window at dpr
// 1.0 ends 1936x1056, not the declared 1936x1048). A trace of one call of
// StealthHoldDeclaredMaximized: it keeps the WINDOWPOS as it came in and, when
// it goes out of scope, logs flags, x/y/cx/cy in and out, IsZoomed, the size
// mode, the declared maximized window and why the hold did not apply, if it did
// not. Reason() names the early return.
class StealthFrameHoldTrace {
 public:
  StealthFrameHoldTrace(nsIWidget& aWidget, const WINDOWPOS* aPos);
  ~StealthFrameHoldTrace();
  void Reason(const char* aReason) { mReason = aReason; }

 private:
  nsIWidget& mWidget;
  const WINDOWPOS* mPos;
  WINDOWPOS mIn;
  const char* mReason = "held";
};

// Level Debug: WM_GETMINMAXINFO, the MINMAXINFO as Windows built it and as the
// declared maximized window leaves it (aBefore is a copy taken before).
void StealthFrameLogMinMax(nsIWidget& aWidget, const MINMAXINFO& aBefore,
                           const MINMAXINFO& aAfter);

// Level Debug: WM_WINDOWPOSCHANGED, what Windows applied.
void StealthFrameLogPosChanged(nsIWidget& aWidget, const WINDOWPOS* aPos);

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthFrameLogWin_h
