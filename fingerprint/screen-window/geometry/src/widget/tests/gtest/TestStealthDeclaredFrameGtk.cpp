/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// A REAL GTK window (nsWindow, not HeadlessWidget) on the display the core
// started itself (zoom.stealth.display.core_owned), the one the product runs on
// a Linux server, with the declared frame of retail Firefox on Windows at 125%
// (border 9, popup client top 38). Whether the declared frame answers is the
// core's word and not a look at the display for a window manager.
// Nothing draws a frame around such a window, so its client area starts at its
// own origin: the declared margin is told to a page through the client size
// (GetClientBounds) and the declared window dimensions, never as the offset
// the window's own geometry has. The window is created with
// nsIWidget::CreateTopLevelWindow, the call AppWindow makes.

#include "gtest/gtest.h"
#include "gdk/gdk.h"
#ifdef MOZ_X11
#  include <X11/Xatom.h>
#  include <X11/Xlib.h>
#  include "gdk/gdkx.h"

#  include "X11UndefineNone.h"
#endif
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
    "zoom.stealth.display.core_owned",
};

// The engine on, declaring a 1920x1080 panel at 125% with a 1920x1020 work area
// and the retail frame; every pref back as it was at the end. The core declares
// the display its own unless a test says otherwise.
class Declared {
 public:
  explicit Declared(bool aCoreOwned = true) {
    Preferences::SetBool("zoom.stealth.display.core_owned", aCoreOwned);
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

#ifdef MOZ_X11
// The X display answers as a window manager's does while this object lives: the
// root window names a checking window (_NET_SUPPORTING_WM_CHECK) and lists
// _NET_WM_STATE_FULLSCREEN in _NET_SUPPORTED, which is what GDK asks
// (gdk_x11_screen_supports_net_wm_hint). No window manager is started; the
// properties are all a window manager adds that a widget could read.
class WindowManagerProperties {
 public:
  WindowManagerProperties() {
    mDisplay = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    mRoot = DefaultRootWindow(mDisplay);
    mCheck = XCreateSimpleWindow(mDisplay, mRoot, -10, -10, 1, 1, 0, 0, 0);
    const Atom checkAtom = XInternAtom(mDisplay, "_NET_SUPPORTING_WM_CHECK", X11False);
    const Atom supported = XInternAtom(mDisplay, "_NET_SUPPORTED", X11False);
    const Atom fullscreen = XInternAtom(mDisplay, "_NET_WM_STATE_FULLSCREEN", X11False);
    for (Window w : {mRoot, mCheck}) {
      XChangeProperty(mDisplay, w, checkAtom, XA_WINDOW, 32, PropModeReplace,
                      reinterpret_cast<unsigned char*>(&mCheck), 1);
    }
    XChangeProperty(mDisplay, mRoot, supported, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&fullscreen), 1);
    Settle(true);
  }
  ~WindowManagerProperties() {
    XDeleteProperty(mDisplay, mRoot,
                    XInternAtom(mDisplay, "_NET_SUPPORTED", X11False));
    XDeleteProperty(mDisplay, mRoot,
                    XInternAtom(mDisplay, "_NET_SUPPORTING_WM_CHECK", X11False));
    XDestroyWindow(mDisplay, mCheck);
    Settle(false);
  }

  // GDK learns of the properties from the PropertyNotify events of the root
  // window: run the main loop until it answers as asked, a bounded number of
  // times.
  static bool Answers() {
    return gdk_x11_screen_supports_net_wm_hint(
        gdk_screen_get_default(),
        gdk_atom_intern("_NET_WM_STATE_FULLSCREEN", FALSE));
  }

 private:
  void Settle(bool aWant) {
    for (int i = 0; i < 100 && Answers() != aWant; ++i) {
      XSync(mDisplay, X11False);
      while (g_main_context_iteration(nullptr, false)) {
      }
    }
  }
  Display* mDisplay;
  Window mRoot;
  Window mCheck;
};
#endif

// A top-level window as AppWindow makes it: the widget the platform gives
// nsIWidget::CreateTopLevelWindow (an nsWindow), default border style,
// resizable.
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

// The window's origin plus its client offset is where its client area starts:
// the identity nsWindow::GetScreenBounds, GetClientOffset and WidgetToScreenOffset
// have in Mozilla's code for any frame. The declared frame is on (the client
// size is the window less (18, 47), which is the margin of a popup at 125%), and
// the offset is still the window's own, 0 with no window manager. BrowserParent
// feeds GetClientOffset to the origin a page's popup is placed from. RED on
// c42aad154a by construction: its GetClientOffset returned the declared margin
// (9, 38) while the window with no window manager has no frame, so the sum was
// (9, 38) right of and below WidgetToScreenOffset, and so was GetClientBounds.
TEST(StealthClientToWindowMargin, AGtkWindowsClientOffsetIsItsOwnNotTheDeclaredMargin)
{
  const Declared declared;
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);

  // The declared frame answers for this window (the old hook's condition).
  ASSERT_EQ(window->GetBounds().Size() - window->GetClientBounds().Size(),
            LayoutDeviceIntSize(18, 47));

  EXPECT_EQ(window->GetScreenBounds().TopLeft() + window->GetClientOffset(),
            window->WidgetToScreenOffset());
  EXPECT_EQ(window->GetClientBounds().TopLeft(), window->WidgetToScreenOffset());
  EXPECT_EQ(window->GetClientOffset(), LayoutDeviceIntPoint(0, 0));

  window->Destroy();
}

// A display WITH a window manager and the pref true still takes the declared frame.
// RED on bc7f2cab65: NoWindowManager() returned false with a window manager, so the frame was Mozilla's.
#ifdef MOZ_X11
TEST(StealthClientToWindowMargin, ADisplayWithAWindowManagerStillTakesTheDeclaredFrameWhenTheCoreOwnsIt)
{
  ASSERT_TRUE(GDK_IS_X11_DISPLAY(gdk_display_get_default()));
  const WindowManagerProperties windowManager;
  ASSERT_TRUE(WindowManagerProperties::Answers());
  const Declared declared;
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);

  EXPECT_EQ(window->GetBounds().Size() - window->GetClientBounds().Size(),
            LayoutDeviceIntSize(18, 47));
  EXPECT_EQ(window->GetClientOffset(), LayoutDeviceIntPoint(0, 0));

  window->Destroy();
}
#endif

// The core did not declare the display its own (the pref is false, stock
// Firefox) while every screen pref is declared: Mozilla's path answers, the
// client area is the window's own, with no declared frame inside it. RED on
// bc7f2cab65 by construction: with no window manager it took the declared frame
// whatever the pref said, so the difference was (18, 47).
TEST(StealthClientToWindowMargin, APrefFalseTakesMozillasClientAreaNotTheDeclaredFrame)
{
  const Declared declared(false);
  nsCOMPtr<nsIWidget> window = CreateTopLevel();
  ASSERT_TRUE(window);

  EXPECT_NE(window->GetBounds().Size() - window->GetClientBounds().Size(),
            LayoutDeviceIntSize(18, 47));
  EXPECT_EQ(window->GetClientOffset(), LayoutDeviceIntPoint(0, 0));

  window->Destroy();
}
