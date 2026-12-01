/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// TEMPORARY: see StealthFrameLogWin.h. Removed before the series PR.

#include "StealthFrameLogWin.h"

#include <windows.h>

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
}

}  // namespace mozilla::widget
