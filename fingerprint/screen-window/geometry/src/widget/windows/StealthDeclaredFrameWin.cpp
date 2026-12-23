/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthDeclaredFrameWin.h"

#include <algorithm>

#include "StealthDeclarationGate.h"
#include "WinUtils.h"
#include "mozilla/widget/StealthDeclaredFrame.h"
#include "nsIWidget.h"

namespace mozilla::widget {

namespace {

// A window has a frame to declare when its style gives it a caption or a
// sizing border. A window created without (BorderStyle::None, a WS_POPUP) is
// all client area, as Windows has it.
bool StyleHasFrame(nsIWidget& aWidget) {
  HWND wnd = static_cast<HWND>(aWidget.GetNativeData(NS_NATIVE_WINDOW));
  if (!wnd) {
    return false;
  }
  const LONG_PTR style = ::GetWindowLongPtr(wnd, GWL_STYLE);
  return !!(style & (WS_CAPTION | WS_THICKFRAME));
}

}  // namespace

int StealthGetSystemMetricsForDpi(int aIndex, UINT aDpi) {
  const Maybe<gfx::StealthWindowFrame> frame = gfx::StealthDeclaredWindowFrame();
  if (frame) {
    switch (aIndex) {
      case SM_CXPADDEDBORDER:
        return 0;
      case SM_CXFRAME:
      case SM_CYFRAME:
        return frame->mBorder;
      case SM_CYCAPTION:
        return std::max(0, frame->mPopupClientTop - frame->mBorder);
      default:
        break;
    }
  }
  return WinUtils::GetSystemMetricsForDpi(aIndex, aDpi);
}

void StealthDeclaredMinimumConstraint(const DesktopIntSize& aAsked,
                                      double aScale, DesktopIntSize& aMin) {
  const Maybe<gfx::StealthWindowFrame> frame = gfx::StealthDeclaredWindowFrame();
  if (!frame) {
    return;
  }
  aMin.width = std::max(NSToIntRound(frame->mMinTrackWidth / aScale),
                        aAsked.width);
  aMin.height = std::max(NSToIntRound(frame->mMinTrackHeight / aScale),
                         aAsked.height);
}

void StealthDeclaredMinimumTrackSize(nsIWidget& aWidget, LPARAM aLParam) {
  const Maybe<gfx::StealthWindowFrame> frame = gfx::StealthDeclaredWindowFrame();
  if (!frame || !StealthHasDeclaredFrame(&aWidget)) {
    return;
  }
  MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(aLParam);
  mmi->ptMinTrackSize.x = frame->mMinTrackWidth;
  mmi->ptMinTrackSize.y = frame->mMinTrackHeight;
}

bool StealthHasDeclaredResizeBorder() {
  return gfx::StealthDeclaredWindowFrame().isSome();
}

StealthResizeMargins StealthDeclaredResizeMargins() {
  const Maybe<gfx::StealthWindowFrame> frame = gfx::StealthDeclaredWindowFrame();
  const int border = frame ? frame->mBorder : 0;
  return {border, border};
}

bool StealthHasDeclaredNormalMargin(nsIWidget* aWidget, bool aCustomNonClient,
                                    DWORD aStyle) {
  return !aCustomNonClient && (aStyle & (WS_CAPTION | WS_THICKFRAME)) &&
         StealthDeclaredFrameMargin(aWidget, nsSizeMode_Normal,
                                    /* aCustomTitlebar */ false)
             .isSome();
}

LayoutDeviceIntMargin StealthDeclaredNormalMargin(nsIWidget* aWidget) {
  return StealthDeclaredFrameMargin(aWidget, nsSizeMode_Normal,
                                    /* aCustomTitlebar */ false)
      .valueOr(LayoutDeviceIntMargin());
}

bool StealthDeclaredNonClientCalcSize(nsIWidget& aWidget, WPARAM aWParam,
                                      LPARAM aLParam, LRESULT* aRetValue,
                                      bool aCustomNonClient, bool aHandled) {
  if (aHandled || aCustomNonClient || !StyleHasFrame(aWidget)) {
    return aHandled;
  }
  const Maybe<LayoutDeviceIntMargin> margin = StealthDeclaredFrameMargin(
      &aWidget, aWidget.SizeMode(), /* aCustomTitlebar */ false);
  if (!margin) {
    return aHandled;
  }
  // As Mozilla's own handling of the message: with wParam TRUE, lParam is a
  // NCCALCSIZE_PARAMS whose first rectangle is the proposed window rectangle;
  // with FALSE it is that rectangle itself. What it holds on return is the
  // client area, and the answer is 0.
  RECT* rect = aWParam
                   ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(aLParam)->rgrc[0]
                   : reinterpret_cast<RECT*>(aLParam);
  rect->top += margin->top;
  rect->left += margin->left;
  rect->right -= margin->right;
  rect->bottom -= margin->bottom;
  // A width and a height of at least 1, which WebRender and ANGLE need.
  rect->right = std::max(rect->right, rect->left + 1);
  rect->bottom = std::max(rect->bottom, rect->top + 1);
  *aRetValue = 0;
  return true;
}

void StealthDeclaredMaximizedTrackSize(nsIWidget& aWidget, LPARAM aLParam) {
  if (!StealthHasDeclaredFrame(&aWidget)) {
    return;
  }
  const Maybe<LayoutDeviceIntRect> maximized =
      gfx::StealthDeclaredMaximizedWindow();
  if (!maximized) {
    return;
  }
  MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(aLParam);
  // The maximized size answered is the smallest the window may take (the
  // ptMinTrackSize nsWindow has just set), which no work area is smaller than,
  // so the answer never covers the host's work area and the window manager does
  // not rebase it on the host's monitor (xxxInitSendValidateMinMaxInfoEx:
  // invisible_WindowMaximize, notes/minmax-maximize.md). The declared rectangle
  // is written once, by StealthHoldDeclaredMaximized, on the WINDOWPOS. The
  // largest size the window may take still grows to the declared one, so a
  // declared area larger than the host's is allowed.
  mmi->ptMaxSize.x = mmi->ptMinTrackSize.x;
  mmi->ptMaxSize.y = mmi->ptMinTrackSize.y;
  mmi->ptMaxTrackSize.x =
      std::max<LONG>(mmi->ptMaxTrackSize.x, maximized->Width());
  mmi->ptMaxTrackSize.y =
      std::max<LONG>(mmi->ptMaxTrackSize.y, maximized->Height());
}

// The rule by which the window manager takes the rectangle of a maximized
// window with a caption: it replaces it with the work area of its monitor
// inflated by the frame unless one of these four tests holds, which compare the
// position and the SIZE, not the edges:
//   work.left < pos.x || work.top < pos.y ||
//   pos.cx < work.right - work.left || pos.cy < work.bottom - work.top
// ("does not contain": the rectangle is kept). Source: win32kfull.sys
// 10.0.26100.9974, sha256
// 0bac0db1c1e79880770bfcce4379799855f2fca47f04c042203a1823aad6700c,
// CheckFullScreen at 0x1401fe830, called by xxxCalcValidRects
// (invisible_WindowMaximize,
// analysis/win32kfull-10.0.26100.9974/CheckFullScreen-0x1401fe830.c and
// notes/maximized-rect-fixup.md).
bool StealthWindowManagerTakesMaximizedRect(const WINDOWPOS& aPos,
                                            const RECT& aWork) {
  return !(aWork.left < aPos.x || aWork.top < aPos.y ||
           aPos.cx < aWork.right - aWork.left ||
           aPos.cy < aWork.bottom - aWork.top);
}

void StealthHoldDeclaredMaximized(nsIWidget& aWidget, WINDOWPOS* aPos) {
  if ((aPos->flags & SWP_NOMOVE) || (aPos->flags & SWP_NOSIZE) ||
      aWidget.SizeMode() == nsSizeMode_Fullscreen ||
      !StealthHasDeclaredFrame(&aWidget)) {
    return;
  }
  const HWND wnd = static_cast<HWND>(aWidget.GetNativeData(NS_NATIVE_WINDOW));
  if (!wnd || !::IsZoomed(wnd)) {
    return;
  }
  const Maybe<LayoutDeviceIntRect> maximized =
      gfx::StealthDeclaredMaximizedWindow();
  if (!maximized) {
    return;
  }
  aPos->x = maximized->X();
  aPos->y = maximized->Y();
  aPos->cx = maximized->Width();
  aPos->cy = maximized->Height();
  // After this message Windows replaces the rectangle of a maximized window
  // with a caption by the work area of its monitor inflated by the frame, the
  // host's, whenever the rectangle reaches that work area by the rule of
  // win32kfull CheckFullScreen, which compares the position and the size and
  // not the edges (StealthWindowManagerTakesMaximizedRect). A rectangle that
  // does not reach it is kept. So the real window starts one pixel below the
  // top of the host's work area, with the declared size. Its position is not
  // what a page reads: the window origin a content process gets is the
  // declared one, and the parent maps every screen point by the
  // difference (dom/ipc/StealthWindowOrigin.h, StealthScreenToReal.h).
  RECT rect = {aPos->x, aPos->y, aPos->x + aPos->cx, aPos->y + aPos->cy};
  MONITORINFO monitor = {sizeof(monitor)};
  if (::GetMonitorInfoW(::MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST),
                        &monitor) &&
      StealthWindowManagerTakesMaximizedRect(*aPos, monitor.rcWork)) {
    aPos->y = monitor.rcWork.top + 1;
  }
}

}  // namespace mozilla::widget
