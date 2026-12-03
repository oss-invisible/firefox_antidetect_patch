/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// TEMPORARY: see StealthFrameLogWin.h. Removed before the series PR.

#include "StealthFrameLogWin.h"

#include <stdio.h>
#include <windows.h>

#include "StealthDeclarationGate.h"
#include "WinUtils.h"
#include "mozilla/Logging.h"
#include "nsIWidget.h"
#include "nsIWidgetListener.h"
#include "nsThreadUtils.h"
#include "nsWindow.h"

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
          ("TEMP HoldDeclaredMaximized: ran=1 msgSeq=%u %s flagsIn=0x%x flagsOut=0x%x "
           "in=(%d,%d,%d,%d) out=(%d,%d,%d,%d) zoomed=%d sizeMode=%d "
           "declaredMaximized=(%d,%d,%d,%d) declared=%d",
           unsigned(StealthFrameMsgScope::CurrentSeq(wnd)), mReason,
           unsigned(mIn.flags), unsigned(mPos->flags), mIn.x, mIn.y,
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
          ("TEMP MinMax: msgSeq=%u zoomed=%d maxPosition=(%ld,%ld)->(%ld,%ld) "
           "maxSize=(%ld,%ld)->(%ld,%ld) maxTrack=(%ld,%ld)->(%ld,%ld) "
           "minTrack=(%ld,%ld)",
           unsigned(StealthFrameMsgScope::CurrentSeq(wnd)),
           wnd && ::IsZoomed(wnd) ? 1 : 0, aBefore.ptMaxPosition.x,
           aBefore.ptMaxPosition.y, aAfter.ptMaxPosition.x,
           aAfter.ptMaxPosition.y, aBefore.ptMaxSize.x, aBefore.ptMaxSize.y,
           aAfter.ptMaxSize.x, aAfter.ptMaxSize.y, aBefore.ptMaxTrackSize.x,
           aBefore.ptMaxTrackSize.y, aAfter.ptMaxTrackSize.x,
           aAfter.ptMaxTrackSize.y, aAfter.ptMinTrackSize.x,
           aAfter.ptMinTrackSize.y));
}

namespace {

// Per window: the sequence of its traced messages, and the WM_WINDOWPOSCHANGING
// that arrived since its last WM_WINDOWPOSCHANGED. Sixteen windows, the oldest
// slot reused.
struct WindowSeq {
  HWND wnd;
  uint32_t seq;
  uint32_t changing;
  uint32_t lastChanging;
};
thread_local WindowSeq sWindows[16];
thread_local uint32_t sWindowsNext = 0;
thread_local StealthFrameMsgScope* sMsgTop = nullptr;
thread_local StealthFrameCallScope* sCallTop = nullptr;
thread_local uint32_t sCallSeq = 0;

WindowSeq& SeqFor(HWND aWnd) {
  for (WindowSeq& w : sWindows) {
    if (w.wnd == aWnd) {
      return w;
    }
  }
  WindowSeq& w = sWindows[sWindowsNext++ % 16];
  w = WindowSeq{aWnd, 0, 0, 0};
  return w;
}

bool Traced(UINT aMsg) {
  return aMsg == WM_GETMINMAXINFO || aMsg == WM_WINDOWPOSCHANGING ||
         aMsg == WM_NCCALCSIZE || aMsg == WM_WINDOWPOSCHANGED ||
         aMsg == WM_SIZE;
}

const char* MsgName(UINT aMsg) {
  switch (aMsg) {
    case WM_GETMINMAXINFO:
      return "GETMINMAXINFO";
    case WM_WINDOWPOSCHANGING:
      return "CHANGING";
    case WM_NCCALCSIZE:
      return "NCCALCSIZE";
    case WM_WINDOWPOSCHANGED:
      return "CHANGED";
    case WM_SIZE:
      return "SIZE";
    default:
      return "?";
  }
}

// The data of the message, as lParam holds it now.
void Payload(char* aBuf, size_t aLen, UINT aMsg, WPARAM aWParam,
             LPARAM aLParam) {
  aBuf[0] = 0;
  switch (aMsg) {
    case WM_GETMINMAXINFO: {
      const MINMAXINFO* m = reinterpret_cast<const MINMAXINFO*>(aLParam);
      if (m) {
        snprintf(aBuf, aLen,
                 "maxPos=(%ld,%ld) maxSize=(%ld,%ld) maxTrack=(%ld,%ld) "
                 "minTrack=(%ld,%ld)",
                 m->ptMaxPosition.x, m->ptMaxPosition.y, m->ptMaxSize.x,
                 m->ptMaxSize.y, m->ptMaxTrackSize.x, m->ptMaxTrackSize.y,
                 m->ptMinTrackSize.x, m->ptMinTrackSize.y);
      }
      break;
    }
    case WM_WINDOWPOSCHANGING:
    case WM_WINDOWPOSCHANGED: {
      const WINDOWPOS* p = reinterpret_cast<const WINDOWPOS*>(aLParam);
      if (p) {
        snprintf(aBuf, aLen, "flags=0x%x pos=(%d,%d,%d,%d)", unsigned(p->flags),
                 p->x, p->y, p->cx, p->cy);
      }
      break;
    }
    case WM_NCCALCSIZE: {
      if (aWParam) {
        const NCCALCSIZE_PARAMS* n =
            reinterpret_cast<const NCCALCSIZE_PARAMS*>(aLParam);
        if (n) {
          snprintf(aBuf, aLen,
                   "wParam=1 rect0=(%ld,%ld,%ld,%ld) rect1=(%ld,%ld,%ld,%ld) "
                   "rect2=(%ld,%ld,%ld,%ld) pos=%s flags=0x%x (%d,%d,%d,%d)",
                   n->rgrc[0].left, n->rgrc[0].top, n->rgrc[0].right,
                   n->rgrc[0].bottom, n->rgrc[1].left, n->rgrc[1].top,
                   n->rgrc[1].right, n->rgrc[1].bottom, n->rgrc[2].left,
                   n->rgrc[2].top, n->rgrc[2].right, n->rgrc[2].bottom,
                   n->lppos ? "yes" : "no", n->lppos ? unsigned(n->lppos->flags) : 0u,
                   n->lppos ? n->lppos->x : 0, n->lppos ? n->lppos->y : 0,
                   n->lppos ? n->lppos->cx : 0, n->lppos ? n->lppos->cy : 0);
        }
      } else {
        const RECT* r = reinterpret_cast<const RECT*>(aLParam);
        if (r) {
          snprintf(aBuf, aLen, "wParam=0 rect=(%ld,%ld,%ld,%ld)", r->left,
                   r->top, r->right, r->bottom);
        }
      }
      break;
    }
    case WM_SIZE:
      snprintf(aBuf, aLen, "type=%u client=%dx%d", unsigned(aWParam),
               int(LOWORD(aLParam)), int(HIWORD(aLParam)));
      break;
    default:
      break;
  }
}

// IsZoomed, the size mode, the window and client rectangles, the monitor and
// its work area.
void State(char* aBuf, size_t aLen, HWND aWnd, int aSizeMode) {
  RECT window = {};
  RECT client = {};
  ::GetWindowRect(aWnd, &window);
  ::GetClientRect(aWnd, &client);
  MONITORINFO monitor = {};
  monitor.cbSize = sizeof(monitor);
  ::GetMonitorInfo(::MonitorFromWindow(aWnd, MONITOR_DEFAULTTOPRIMARY),
                   &monitor);
  snprintf(aBuf, aLen,
           "sizeMode=%d zoomed=%d iconic=%d window=(%ld,%ld,%ld,%ld) "
           "client=(%ld,%ld,%ld,%ld) monitor=(%ld,%ld,%ld,%ld) "
           "work=(%ld,%ld,%ld,%ld)",
           aSizeMode, ::IsZoomed(aWnd) ? 1 : 0, ::IsIconic(aWnd) ? 1 : 0,
           window.left, window.top, window.right, window.bottom, client.left,
           client.top, client.right, client.bottom, monitor.rcMonitor.left,
           monitor.rcMonitor.top, monitor.rcMonitor.right,
           monitor.rcMonitor.bottom, monitor.rcWork.left, monitor.rcWork.top,
           monitor.rcWork.right, monitor.rcWork.bottom);
}

int SizeModeOf(HWND aWnd) {
  if (!NS_IsMainThread()) {
    return -1;
  }
  nsWindow* window = WinUtils::GetNSWindowPtr(aWnd);
  return window ? int(window->SizeMode()) : -1;
}

unsigned WndId(HWND aWnd) { return unsigned(reinterpret_cast<uintptr_t>(aWnd)); }

}  // namespace

StealthFrameMsgScope::StealthFrameMsgScope(HWND aWnd, UINT aMsg, WPARAM aWParam,
                                           LPARAM aLParam)
    : mWnd(aWnd), mMsg(aMsg), mWParam(aWParam), mLParam(aLParam) {
  if (!Traced(aMsg) || !aWnd ||
      !MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug) ||
      (::GetWindowLongPtr(aWnd, GWL_STYLE) & WS_CHILD)) {
    return;
  }
  mActive = true;
  WindowSeq& w = SeqFor(aWnd);
  mSeq = ++w.seq;
  mPrev = sMsgTop;
  mDepth = mPrev ? mPrev->mDepth + 1 : 0;
  sMsgTop = this;
  if (aMsg == WM_WINDOWPOSCHANGING) {
    ++w.changing;
    w.lastChanging = mSeq;
  }
  char payload[320];
  char state[320];
  char call[160];
  Payload(payload, sizeof(payload), aMsg, aWParam, aLParam);
  State(state, sizeof(state), aWnd, SizeModeOf(aWnd));
  StealthFrameCallScope::Chain(call, sizeof(call));
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP Msg in %s seq=%u depth=%d wnd=0x%x call=[%s] %s | %s",
           MsgName(aMsg), unsigned(mSeq), mDepth, WndId(aWnd), call, payload,
           state));
}

StealthFrameMsgScope::~StealthFrameMsgScope() {
  if (!mActive) {
    return;
  }
  sMsgTop = mPrev;
  WindowSeq& w = SeqFor(mWnd);
  char payload[320];
  char state[320];
  char call[160];
  Payload(payload, sizeof(payload), mMsg, mWParam, mLParam);
  State(state, sizeof(state), mWnd, SizeModeOf(mWnd));
  StealthFrameCallScope::Chain(call, sizeof(call));
  // At a CHANGED: how many CHANGING came since the last CHANGED, the sequence
  // number of the last one (a second CHANGING between the hold and the CHANGED
  // shows as a count above 1).
  const unsigned changing = mMsg == WM_WINDOWPOSCHANGED ? unsigned(w.changing) : 0;
  const unsigned lastChanging =
      mMsg == WM_WINDOWPOSCHANGED ? unsigned(w.lastChanging) : 0;
  if (mMsg == WM_WINDOWPOSCHANGED) {
    w.changing = 0;
  }
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP Msg out %s seq=%u depth=%d wnd=0x%x call=[%s] changingSince=%u "
           "lastChanging=%u %s | %s",
           MsgName(mMsg), unsigned(mSeq), mDepth, WndId(mWnd), call, changing,
           lastChanging, payload, state));
}

// static
uint32_t StealthFrameMsgScope::CurrentSeq(HWND aWnd) {
  return sMsgTop && sMsgTop->mWnd == aWnd ? sMsgTop->mSeq : 0;
}

StealthFrameCallScope::StealthFrameCallScope(HWND aWnd, const char* aSite,
                                             int aSizeMode, double aA,
                                             double aB)
    : mWnd(aWnd), mSite(aSite), mSizeMode(aSizeMode) {
  if (!aWnd || !MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    return;
  }
  mActive = true;
  mSeq = ++sCallSeq;
  mPrev = sCallTop;
  sCallTop = this;
  using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
  static const GetDpiForWindowFn sGetDpiForWindow =
      reinterpret_cast<GetDpiForWindowFn>(::GetProcAddress(
          ::GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
  char state[320];
  State(state, sizeof(state), aWnd, SizeModeOf(aWnd));
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP Call enter %s call=%u wnd=0x%x mode=%d a=%.3f b=%.3f dpi=%u %s",
           aSite, unsigned(mSeq), WndId(aWnd), aSizeMode, aA, aB,
           sGetDpiForWindow ? sGetDpiForWindow(aWnd) : 0u, state));
}

StealthFrameCallScope::~StealthFrameCallScope() {
  if (!mActive) {
    return;
  }
  sCallTop = mPrev;
  char state[320];
  State(state, sizeof(state), mWnd, SizeModeOf(mWnd));
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP Call exit %s call=%u wnd=0x%x mode=%d %s", mSite,
           unsigned(mSeq), WndId(mWnd), mSizeMode, state));
}

// static
void StealthFrameCallScope::Chain(char* aBuf, size_t aLen) {
  aBuf[0] = 0;
  const StealthFrameCallScope* stack[8];
  size_t n = 0;
  for (const StealthFrameCallScope* c = sCallTop; c && n < 8; c = c->mPrev) {
    stack[n++] = c;
  }
  size_t used = 0;
  while (n > 0 && used + 1 < aLen) {
    const StealthFrameCallScope* c = stack[--n];
    const int wrote = snprintf(aBuf + used, aLen - used, "%s%s(mode=%d,call=%u)",
                               used ? ">" : "", c->mSite, c->mSizeMode,
                               unsigned(c->mSeq));
    if (wrote < 0 || size_t(wrote) >= aLen - used) {
      break;
    }
    used += size_t(wrote);
  }
  if (!used) {
    snprintf(aBuf, aLen, "none");
  }
}

}  // namespace mozilla::widget
