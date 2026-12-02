/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// TEMPORARY: see StealthFrameLogWin.h. Removed before the series PR.

#include "StealthFrameLogWin.h"

#include <windows.h>

#include "StealthDeclarationGate.h"
#include "mozilla/Logging.h"
#include "nsIWidget.h"
#include "nsIWidgetListener.h"

namespace mozilla::widget {

static LazyLogModule sStealthFrameLog("StealthFrame");

void StealthFrameLogResize(nsIWidget& aWidget, const LayoutDeviceIntSize& aSize,
                           bool aCustomNonClient) {
  if (!MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Info)) {
    return;
  }
  HWND wnd = static_cast<HWND>(aWidget.GetNativeData(NS_NATIVE_WINDOW));
  if (!wnd) {
    return;
  }

  // The host DPI of the window, looked up the way WinUtils does (the function
  // is not in every Windows this runs on).
  using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
  static const GetDpiForWindowFn sGetDpiForWindow =
      reinterpret_cast<GetDpiForWindowFn>(::GetProcAddress(
          ::GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
  const UINT dpi = sGetDpiForWindow ? sGetDpiForWindow(wnd) : 0;

  RECT client = {};
  RECT window = {};
  ::GetClientRect(wnd, &client);
  ::GetWindowRect(wnd, &window);

  MONITORINFO monitor = {};
  monitor.cbSize = sizeof(monitor);
  ::GetMonitorInfo(::MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY),
                   &monitor);

  MOZ_LOG(sStealthFrameLog, LogLevel::Info,
          ("OnResize size=%dx%d dpi=%u clientRect=(%ld,%ld,%ld,%ld) "
           "windowRect=(%ld,%ld,%ld,%ld) customNonClient=%d sizeMode=%d "
           "work=(%ld,%ld,%ld,%ld)",
           aSize.width, aSize.height, dpi, client.left, client.top,
           client.right, client.bottom, window.left, window.top, window.right,
           window.bottom, aCustomNonClient, int(aWidget.SizeMode()),
           monitor.rcWork.left, monitor.rcWork.top, monitor.rcWork.right,
           monitor.rcWork.bottom));
  if (MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    WINDOWPLACEMENT placement = {};
    placement.length = sizeof(placement);
    ::GetWindowPlacement(wnd, &placement);
    const Maybe<LayoutDeviceIntRect> maximized =
        gfx::StealthDeclaredMaximizedWindow();
    MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
            ("TEMP OnResize size=%dx%d zoomed=%d iconic=%d showCmd=%u "
             "placementNormal=(%ld,%ld,%ld,%ld) declaredMaximized=(%d,%d,%d,%d) "
             "declared=%d",
             aSize.width, aSize.height, ::IsZoomed(wnd) ? 1 : 0,
             ::IsIconic(wnd) ? 1 : 0, placement.showCmd,
             placement.rcNormalPosition.left, placement.rcNormalPosition.top,
             placement.rcNormalPosition.right,
             placement.rcNormalPosition.bottom, maximized ? maximized->x : 0,
             maximized ? maximized->y : 0, maximized ? maximized->width : 0,
             maximized ? maximized->height : 0, maximized ? 1 : 0));
  }
}

StealthFrameHoldTrace::StealthFrameHoldTrace(nsIWidget& aWidget,
                                             const WINDOWPOS* aPos)
    : mWidget(aWidget), mPos(aPos), mIn(*aPos) {}

StealthFrameHoldTrace::~StealthFrameHoldTrace() {
  if (!MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    return;
  }
  HWND wnd = static_cast<HWND>(mWidget.GetNativeData(NS_NATIVE_WINDOW));
  const Maybe<LayoutDeviceIntRect> maximized =
      gfx::StealthDeclaredMaximizedWindow();
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP HoldDeclaredMaximized: %s flagsIn=0x%x flagsOut=0x%x "
           "in=(%d,%d,%d,%d) out=(%d,%d,%d,%d) zoomed=%d sizeMode=%d "
           "declaredMaximized=(%d,%d,%d,%d) declared=%d",
           mReason, unsigned(mIn.flags), unsigned(mPos->flags), mIn.x, mIn.y,
           mIn.cx, mIn.cy, mPos->x, mPos->y, mPos->cx, mPos->cy,
           wnd && ::IsZoomed(wnd) ? 1 : 0, int(mWidget.SizeMode()),
           maximized ? maximized->x : 0, maximized ? maximized->y : 0,
           maximized ? maximized->width : 0, maximized ? maximized->height : 0,
           maximized ? 1 : 0));
}

void StealthFrameLogMinMax(nsIWidget& aWidget, const MINMAXINFO& aBefore,
                           const MINMAXINFO& aAfter) {
  if (!MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    return;
  }
  HWND wnd = static_cast<HWND>(aWidget.GetNativeData(NS_NATIVE_WINDOW));
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP MinMax: zoomed=%d maxPosition=(%ld,%ld)->(%ld,%ld) "
           "maxSize=(%ld,%ld)->(%ld,%ld) maxTrack=(%ld,%ld)->(%ld,%ld) "
           "minTrack=(%ld,%ld)",
           wnd && ::IsZoomed(wnd) ? 1 : 0, aBefore.ptMaxPosition.x,
           aBefore.ptMaxPosition.y, aAfter.ptMaxPosition.x,
           aAfter.ptMaxPosition.y, aBefore.ptMaxSize.x, aBefore.ptMaxSize.y,
           aAfter.ptMaxSize.x, aAfter.ptMaxSize.y, aBefore.ptMaxTrackSize.x,
           aBefore.ptMaxTrackSize.y, aAfter.ptMaxTrackSize.x,
           aAfter.ptMaxTrackSize.y, aAfter.ptMinTrackSize.x,
           aAfter.ptMinTrackSize.y));
}

void StealthFrameLogPosChanged(nsIWidget& aWidget, const WINDOWPOS* aPos) {
  if (!aPos || !MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    return;
  }
  HWND wnd = static_cast<HWND>(aWidget.GetNativeData(NS_NATIVE_WINDOW));
  RECT window = {};
  if (wnd) {
    ::GetWindowRect(wnd, &window);
  }
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP PosChanged: flags=0x%x pos=(%d,%d,%d,%d) zoomed=%d "
           "sizeMode=%d windowRect=(%ld,%ld,%ld,%ld)",
           unsigned(aPos->flags), aPos->x, aPos->y, aPos->cx, aPos->cy,
           wnd && ::IsZoomed(wnd) ? 1 : 0, int(aWidget.SizeMode()), window.left,
           window.top, window.right, window.bottom));
}

}  // namespace mozilla::widget
