/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The frame of a REAL GTK window (nsWindow, not HeadlessWidget) on an X display
// with no window manager (Xvfb, the way the engine runs on Linux servers) is the
// declared frame (widget/gtk/StealthFrameGtk, the shared margin in
// widget/StealthDeclaredFrame). The product never creates a HeadlessWidget:
// headless is a real window on a hidden display. With no window manager nobody
// draws a frame, so the margin from a window to its client area was zero for
// every window, and a maximize request went to a window manager that does not
// exist and changed nothing. Every test here creates the window with
// nsIWidget::CreateTopLevelWindow, the call AppWindow makes, and reads it
// through the widget's own getters. They need the display they are run on to
// have no window manager, as the CI's Xvfb has.
//
// The frame is the one retail Firefox has at 125%: border 9, popup client top
// 38, on a declared 1920x1080 screen with a 1920x1020 work area (the declared
// taskbar is 48 CSS pixels, 60 device pixels at 125%).
//
// Each test is RED on the code before the hooks: the margin was empty, the
// client area was the window, and a maximize left the window where it was.

#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/widget/InitData.h"
#include "nsCOMPtr.h"
#include "nsIWidget.h"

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
// and the frame of that scale; every pref back as it was at the end.
class Declared {
 public:
  Declared() {
    Preferences::SetInt("zoom.stealth.fpp.hw_seed", 7);
    Preferences::SetInt("zoom.stealth.screen.frame_border", 9);
    Preferences::SetInt("zoom.stealth.screen.maximized_ui", 106);
    Preferences::SetInt("zoom.stealth.screen.popup_ui", 89);
    Preferences::SetInt("zoom.stealth.screen.popup_client_top", 38);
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
// nsIWidget::CreateTopLevelWindow (an nsWindow), created at (100, 100) with the
// default border style, resizable.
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

}  // namespace

// A popup-style window (no custom titlebar) at the 1.25 frame: resized to
// 1618x926 it reports a 1600x879 client area and a (38, 9, 9, 9) margin, the
// widget's two answers that SizeShell and SizeOpenedWindow derive a popup's size
// from. RED on the old code: the margin was empty and the client area was the
// whole 1618x926 window.
TEST(StealthDeclaredFrameGtk, APopupStyleWindowHasTheDeclaredClientAndMargin)
{
  const Declared declared;
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);
  // The desktop pixel is the device pixel on the CI's display.
  ASSERT_EQ(window->GetDesktopToDeviceScale().scale, 1.0f);

  window->Resize(DesktopSize(1618, 926), true);
  EXPECT_EQ(window->GetBounds().Size(), LayoutDeviceIntSize(1618, 926));
  EXPECT_EQ(window->GetClientBounds().Size(), LayoutDeviceIntSize(1600, 879));
  EXPECT_EQ(window->GetClientSize(), LayoutDeviceIntSize(1600, 879));
  EXPECT_EQ(window->GetClientOffset(), LayoutDeviceIntPoint(9, 38));
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            LayoutDeviceIntMargin(38, 9, 9, 9));

  window->Destroy();
}

// With no window manager to maximize it, the window is resized to the declared
// maximized window: the declared work area (1920x1020) inflated by the border on
// every side, at (-border, -border), as a maximized Windows window is. Its size
// mode is maximized, and leaving the size mode restores the rectangle it had.
// RED on the old code: gtk_window_maximize asked a window manager that does not
// exist, the window stayed where it was and its size mode stayed normal.
TEST(StealthDeclaredFrameGtk, AMaximizedWindowIsTheDeclaredWorkAreaInflated)
{
  const Declared declared;
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);
  ASSERT_EQ(window->GetDesktopToDeviceScale().scale, 1.0f);
  const LayoutDeviceIntRect before = window->GetScreenBounds();

  window->SetSizeMode(nsSizeMode_Maximized);
  EXPECT_EQ(window->SizeMode(), nsSizeMode_Maximized);
  EXPECT_EQ(window->GetScreenBounds(), LayoutDeviceIntRect(-9, -9, 1938, 1038));
  EXPECT_EQ(window->GetClientBounds().Size(),
            LayoutDeviceIntSize(1938 - 18, 1038 - 38 - 9));

  window->SetSizeMode(nsSizeMode_Normal);
  EXPECT_EQ(window->SizeMode(), nsSizeMode_Normal);
  EXPECT_EQ(window->GetScreenBounds(), before);

  window->Destroy();
}

// The engine off is stock Firefox: no frame, the client area is the window, and
// nothing maximizes without a window manager.
TEST(StealthDeclaredFrameGtk, TheEngineOffLeavesMozillasFrame)
{
  for (const char* pref : kPrefs) {
    Preferences::ClearUser(pref);
  }
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);

  window->Resize(DesktopSize(1618, 926), true);
  EXPECT_EQ(window->GetClientBounds().Size(), window->GetBounds().Size());
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            LayoutDeviceIntMargin());

  window->Destroy();
}
