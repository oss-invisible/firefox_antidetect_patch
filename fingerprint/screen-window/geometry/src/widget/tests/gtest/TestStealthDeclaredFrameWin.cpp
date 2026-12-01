/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The frame of a REAL Windows window (nsWindow, not HeadlessWidget) is the
// declared frame (widget/windows/StealthDeclaredFrameWin, the shared margin in
// widget/StealthDeclaredFrame). The product never creates a HeadlessWidget:
// headless is a real window on a hidden desktop, so a popup's client area, its
// frame and the maximized rectangle came from the HOST (DefWindowProc's
// WM_NCCALCSIZE, AdjustWindowRectEx and GetSystemMetricsForDpi at the host's
// DPI, the host's work area in WM_GETMINMAXINFO). Every test here creates the
// window with nsIWidget::CreateTopLevelWindow, the call AppWindow makes, and
// reads it through the widget's own getters.
//
// The frame is the one retail Firefox has at 125%: border 9, popup client top
// 38, on a declared 1920x1080 screen with a 1920x1020 work area (the declared
// taskbar is 48 CSS pixels, 60 device pixels at 125%).
//
// Each test is RED on the code before the hooks: the client area, the margin and
// the maximized rectangle were the host's, which depend on the machine's DPI
// and theme and are never (38, 9, 9, 9) around a 1618x926 window.

#include <windows.h>

#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/widget/InitData.h"
#include "nsCOMPtr.h"
#include "nsIWidget.h"
#include "windows/StealthDeclaredFrameWin.h"

using namespace mozilla;

namespace {

const char* const kPrefs[] = {
    "zoom.stealth.fpp.hw_seed",
    "zoom.stealth.screen.frame_border",
    "zoom.stealth.screen.maximized_ui",
    "zoom.stealth.screen.popup_ui",
    "zoom.stealth.screen.popup_client_top",
    "zoom.stealth.screen.avail_device_width",
    "zoom.stealth.screen.avail_device_height",
    "zoom.stealth.screen.device_width",
    "zoom.stealth.screen.device_height",
    "layout.css.devPixelsPerPx",
};

// The engine on, declaring a 1920x1080 panel at 125% with a 1920x1020 work area
// and a frame of border aBorder and popup client top aPopupClientTop; every
// pref back as it was at the end.
class Declared {
 public:
  Declared(int32_t aBorder, int32_t aPopupClientTop) {
    Preferences::SetInt("zoom.stealth.fpp.hw_seed", 7);
    Preferences::SetInt("zoom.stealth.screen.frame_border", aBorder);
    Preferences::SetInt("zoom.stealth.screen.maximized_ui", 106);
    Preferences::SetInt("zoom.stealth.screen.popup_ui", 89);
    Preferences::SetInt("zoom.stealth.screen.popup_client_top",
                        aPopupClientTop);
    Preferences::SetInt("zoom.stealth.screen.avail_device_width", 1920);
    Preferences::SetInt("zoom.stealth.screen.avail_device_height", 1020);
    Preferences::SetInt("zoom.stealth.screen.device_width", 1920);
    Preferences::SetInt("zoom.stealth.screen.device_height", 1080);
    Preferences::SetFloat("layout.css.devPixelsPerPx", 1.25f);
  }
  ~Declared() {
    for (const char* pref : kPrefs) {
      Preferences::ClearUser(pref);
    }
  }
};

// A top-level window as AppWindow makes it: the widget the platform gives
// nsIWidget::CreateTopLevelWindow (an nsWindow), created with the default
// border style, resizable.
already_AddRefed<nsIWidget> CreateTopLevel() {
  nsCOMPtr<nsIWidget> window = nsIWidget::CreateTopLevelWindow();
  if (!window) {
    return nullptr;
  }
  widget::InitData init;
  init.mWindowType = widget::WindowType::TopLevel;
  init.mResizable = true;
  if (NS_FAILED(window->Create(nullptr, LayoutDeviceIntRect(100, 100, 800, 600),
                               init))) {
    return nullptr;
  }
  return window.forget();
}

HWND NativeWindow(nsIWidget* aWindow) {
  return static_cast<HWND>(aWindow->GetNativeData(NS_NATIVE_WINDOW));
}

// The window rectangle in DEVICE pixels, exactly: the widget's own Resize goes
// through the desktop scale and its rounding; a test about the frame wants the
// pixels. The message the window gets is the one every resize sends.
void SetWindowRect(nsIWidget* aWindow, int aX, int aY, int aWidth,
                   int aHeight) {
  ASSERT_TRUE(::SetWindowPos(NativeWindow(aWindow), nullptr, aX, aY, aWidth,
                             aHeight, SWP_NOZORDER | SWP_NOACTIVATE));
}

}  // namespace

// A popup-style window (no custom titlebar) at the 1.25 frame: resized to
// 1618x926 it reports a 1600x879 client area and a (38, 9, 9, 9) margin, the
// widget's two answers that SizeShell and SizeOpenedWindow derive a popup's size
// from. RED on the old code: WM_NCCALCSIZE went to DefWindowProc and the margin
// to AdjustWindowRectEx, both the host's frame.
TEST(StealthDeclaredFrameWin, APopupStyleWindowHasTheDeclaredClientAndMargin)
{
  const Declared declared(9, 38);
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);

  SetWindowRect(window, 100, 100, 1618, 926);
  EXPECT_EQ(window->GetScreenBounds().Size(), LayoutDeviceIntSize(1618, 926));
  EXPECT_EQ(window->GetClientBounds().Size(), LayoutDeviceIntSize(1600, 879));
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            LayoutDeviceIntMargin(38, 9, 9, 9));
  // The client origin is the screen origin of the client area the same margin
  // gives: the same area, whoever asks.
  EXPECT_EQ(window->WidgetToScreenOffset(),
            LayoutDeviceIntPoint(100 + 9, 100 + 38));

  window->Destroy();
}

// Maximized, the window is the declared maximized window: the declared work
// area (1920x1020) inflated by the border on every side, at (-border, -border),
// as a maximized Windows window is, whatever the host's work area is. Its client
// area is that minus the popup margin, which is the same in both size modes.
// RED on the old code: WM_GETMINMAXINFO gave the host's work area (and its
// largest track size, which a host smaller than the declared screen would
// clamp).
TEST(StealthDeclaredFrameWin, AMaximizedWindowIsTheDeclaredWorkAreaInflated)
{
  const Declared declared(9, 38);
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);

  window->Show(true);
  window->SetSizeMode(nsSizeMode_Maximized);
  ASSERT_EQ(window->SizeMode(), nsSizeMode_Maximized);
  EXPECT_EQ(window->GetScreenBounds(), LayoutDeviceIntRect(-9, -9, 1938, 1038));
  EXPECT_EQ(window->GetClientBounds().Size(),
            LayoutDeviceIntSize(1938 - 18, 1038 - 38 - 9));
  // The margin the widget answers for sizing is still the normal one.
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            LayoutDeviceIntMargin(38, 9, 9, 9));

  window->Destroy();
}

// A window with the custom titlebar, as browser.xhtml asks for: no caption on
// top, the border on the other three sides, from the declared border and not
// from SM_CXFRAME at the host's DPI. A frame of 7 and a client top of 33 is no
// host's frame (the host's is 8 or more), so the test cannot pass by the host
// coinciding with the declaration. RED on the old code: DefaultResizeMargins
// read the host's metrics.
TEST(StealthDeclaredFrameWin, ACustomTitlebarWindowHasTheDeclaredBorder)
{
  const Declared declared(7, 33);
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);
  window->SetCustomTitlebar(true);

  SetWindowRect(window, 100, 100, 1000, 700);
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            LayoutDeviceIntMargin(0, 7, 7, 7));
  EXPECT_EQ(window->GetClientBounds().Size(),
            LayoutDeviceIntSize(1000 - 14, 700 - 7));

  window->Destroy();
}

// The engine off is stock Firefox: the margin is what AdjustWindowRectEx gives
// for the window's own style.
TEST(StealthDeclaredFrameWin, TheEngineOffLeavesTheHostsFrame)
{
  for (const char* pref : kPrefs) {
    Preferences::ClearUser(pref);
  }
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);
  const HWND wnd = NativeWindow(window);

  RECT host = {200, 200, 400, 400};
  ::AdjustWindowRectEx(&host, ::GetWindowLongPtr(wnd, GWL_STYLE), FALSE,
                       ::GetWindowLongPtr(wnd, GWL_EXSTYLE));
  const LayoutDeviceIntMargin hostMargin(200 - host.top, host.right - 400,
                                         host.bottom - 400, 200 - host.left);
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(), hostMargin);

  window->Destroy();
}

// The frame metrics Windows code asks for at a DPI are the declared frame at
// every DPI: the border for SM_CXFRAME and SM_CYFRAME, the client top less the
// border for SM_CYCAPTION, and no padded border. The host's own DPI (96, 120,
// 144 or 192 on a machine at 100, 125, 150 or 200%) never reaches the frame: a
// window of the 125% persona has the same frame on a host at 144 dpi as on one
// at 96. RED on the host path (WinUtils::GetSystemMetricsForDpi), which gives
// SM_CXFRAME 11 at 144 dpi and 8 at 96.
TEST(StealthDeclaredFrameWin, TheFrameDoesNotDependOnTheHostDpi)
{
  const Declared declared(9, 38);
  for (const UINT dpi : {96u, 120u, 144u, 192u}) {
    SCOPED_TRACE(dpi);
    EXPECT_EQ(widget::StealthGetSystemMetricsForDpi(SM_CXFRAME, dpi), 9);
    EXPECT_EQ(widget::StealthGetSystemMetricsForDpi(SM_CYFRAME, dpi), 9);
    EXPECT_EQ(widget::StealthGetSystemMetricsForDpi(SM_CYCAPTION, dpi), 38 - 9);
    EXPECT_EQ(widget::StealthGetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi), 0);
  }
}
