/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthFrameGtk.h"

#include "StealthDeclarationGate.h"
#include "WidgetUtilsGtk.h"
#include "mozilla/widget/StealthDeclaredFrame.h"
#include "nsIWidgetListener.h"
#include "nsWindow.h"

#ifdef MOZ_X11
#  include <gdk/gdkx.h>
#endif

using namespace mozilla;

namespace mozilla::widget {

namespace {

// An X display with no window manager: nobody answers a request for a state
// (_NET_WM_STATE_FULLSCREEN is what nsWindow::MakeFullScreen asks the same
// question with), and nobody draws a frame around a window.
bool NoWindowManager() {
#ifdef MOZ_X11
  if (!GdkIsX11Display()) {
    return false;
  }
  GdkScreen* screen = gdk_screen_get_default();
  GdkAtom atom = gdk_atom_intern("_NET_WM_STATE_FULLSCREEN", FALSE);
  return screen && !gdk_x11_screen_supports_net_wm_hint(screen, atom);
#else
  return false;
#endif
}

}  // namespace

bool StealthGtkHasDeclaredFrame(nsWindow* aWindow) {
  return StealthHasDeclaredFrame(aWindow) && NoWindowManager();
}

LayoutDeviceIntPoint StealthGtkClientOffset(nsWindow* aWindow) {
  const LayoutDeviceIntMargin margin = StealthDeclaredClientMargin(aWindow);
  return LayoutDeviceIntPoint(margin.left, margin.top);
}

}  // namespace mozilla::widget

// Maximize on an X display with no window manager, beside the fullscreen of
// StealthFullscreenGtk.cpp. gtk_window_maximize is a request to the window
// manager (_NET_WM_STATE_MAXIMIZED_*): with nobody to answer it the window
// stays as it was and its size mode stays normal, where a maximized Windows
// window is the declared maximized window (the declared work area plus a border
// on each side, at (-border, -border)). The decision is taken here, where it
// would be refused: the real X window is resized and moved to the declared
// rectangle, the widget knows its new rectangle at once, then the size mode
// changes and the listener hears it. Leaving restores the rectangle the window
// had. With the engine off, or a window manager, Mozilla's call.
void nsWindow::StealthMaximize(GtkWindow* aWindow) {
  if (!StealthMaximizeWithoutWM(true)) {
    gtk_window_maximize(aWindow);
  }
}

void nsWindow::StealthUnmaximize(GtkWindow* aWindow) {
  if (!StealthMaximizeWithoutWM(false)) {
    gtk_window_unmaximize(aWindow);
  }
}

bool nsWindow::StealthMaximizeWithoutWM(bool aMaximize) {
  if (!mShell || mKioskMonitor.isSome() ||
      !widget::StealthGtkHasDeclaredFrame(this)) {
    return false;
  }
  const Maybe<LayoutDeviceIntRect> declared =
      gfx::StealthDeclaredMaximizedWindow();
  if (!declared) {
    return false;
  }

  const DesktopToLayoutDeviceScale scale = GetDesktopToDeviceScale();
  DesktopRect target;
  nsSizeMode newMode;
  if (aMaximize) {
    if (mSizeMode == nsSizeMode_Maximized) {
      return true;
    }
    if (mSizeMode != nsSizeMode_Normal) {
      // A fullscreen or minimized window: the request is Mozilla's, which
      // no window manager answers.
      return false;
    }
    mStealthRestoreRect = Some(GetScreenBounds() / scale);
    target = *declared / scale;
    newMode = nsSizeMode_Maximized;
  } else {
    if (mSizeMode != nsSizeMode_Maximized) {
      return true;
    }
    target = mStealthRestoreRect.valueOr(GetScreenBounds() / scale);
    mStealthRestoreRect.reset();
    newMode = nsSizeMode_Normal;
  }

  // No window manager stands between the request and the X server, so the
  // window is what was asked for: the widget's own rectangle follows now, as
  // NativeMoveResize does for the windows only we place (popups), and the
  // ConfigureNotify that arrives later finds nothing to change.
  Resize(target, true);
  mClientArea.SizeTo(mLastSizeRequest);
  mClientArea.MoveTo(mLastMoveRequest);
  NotifyWindowMoved(mClientArea.TopLeft());
  DispatchResized();

  mSizeMode = newMode;
  if (mWidgetListener) {
    mWidgetListener->SizeModeChanged(mSizeMode);
  }
  return true;
}
