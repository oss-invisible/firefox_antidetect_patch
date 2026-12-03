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
// lines of nsWindow.cpp that name it (the include and the scopes and calls it
// opens) are its whole extent, in one commit of their own.
// Included by nsWindow.cpp.

#include <stddef.h>
#include <stdint.h>
#include <type_traits>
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

// Level Debug (StealthFrame:4). One "in" line when WindowProcInternal gets a
// WM_GETMINMAXINFO, WM_WINDOWPOSCHANGING, WM_NCCALCSIZE, WM_WINDOWPOSCHANGED or
// WM_SIZE of a top-level window (not a child) and one "out" line when it
// leaves it (after nsWindow's handling and after DefWindowProc, as the message
// took). Both carry a per-window sequence number, the nesting depth, the
// message's own data (MINMAXINFO, WINDOWPOS, the NCCALCSIZE rectangles, the
// WM_SIZE type and size), the window and client rectangle, the monitor and its
// work area, IsZoomed, the size mode and the call of nsWindow's own that
// is on the stack (StealthFrameCallScope). A WM_WINDOWPOSCHANGED also says how
// many WM_WINDOWPOSCHANGING arrived since the previous one.
class StealthFrameMsgScope {
 public:
  StealthFrameMsgScope(HWND aWnd, UINT aMsg, WPARAM aWParam, LPARAM aLParam);
  ~StealthFrameMsgScope();
  // The sequence number of the message being processed for the window (0 when
  // none is): what StealthFrameHoldTrace names.
  static uint32_t CurrentSeq(HWND aWnd);

 private:
  HWND mWnd;
  UINT mMsg;
  WPARAM mWParam;
  LPARAM mLParam;
  bool mActive = false;
  uint32_t mSeq = 0;
  int mDepth = 0;
  StealthFrameMsgScope* mPrev = nullptr;
};

// Level Debug: the marker of a call of nsWindow's own that can make Windows
// send WM_WINDOWPOSCHANGING (Show, ShowWindowWithMode, SetSizeModeInternal,
// Move, Resize): a thread-local stack of site names. The message lines name it;
// the scope logs its own enter and exit lines with the window and client
// rectangles. aA and aB are the asked size for Resize, the asked point for
// Move, aState for Show, the old size mode and DoShowWindow for
// SetSizeModeInternal, -1 otherwise.
class StealthFrameCallScope {
 public:
  StealthFrameCallScope(HWND aWnd, const char* aSite, int aSizeMode, double aA,
                        double aB);
  // The hooks pass the call's own values as they are (a bool, an enum, an
  // enum class, an int); the conversion to the numbers that are logged is done
  // here.
  template <typename M, typename A, typename B>
  StealthFrameCallScope(HWND aWnd, const char* aSite, M aSizeMode, A aA, B aB)
      : StealthFrameCallScope(aWnd, aSite, ToNumber<int>(aSizeMode),
                              ToNumber<double>(aA), ToNumber<double>(aB)) {}
  ~StealthFrameCallScope();
  // The names of the calls on the stack, outermost first, into aBuf.
  static void Chain(char* aBuf, size_t aLen);

 private:
  template <typename R, typename T>
  static R ToNumber(T aValue) {
    if constexpr (std::is_enum_v<T>) {
      return static_cast<R>(static_cast<std::underlying_type_t<T>>(aValue));
    } else {
      return static_cast<R>(aValue);
    }
  }

  HWND mWnd;
  const char* mSite;
  int mSizeMode;
  bool mActive = false;
  uint32_t mSeq = 0;
  StealthFrameCallScope* mPrev = nullptr;
};

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthFrameLogWin_h
