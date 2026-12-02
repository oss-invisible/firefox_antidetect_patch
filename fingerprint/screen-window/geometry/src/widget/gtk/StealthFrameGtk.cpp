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
//
// A window that is not shown yet only records the request
// (mStealthMaximizeOnShow) and keeps its bounds: AppWindow sets the size mode
// before the window is shown and reads the window's size back to fill the
// dimension a page's window.open did not give, and Windows records the mode of
// a hidden window without resizing it. nsWindow::Show applies the record.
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
    if (!mIsShown) {
      mStealthMaximizeOnShow = true;
      return true;
    }
    mStealthRestoreRect = Some(GetScreenBounds() / scale);
    target = *declared / scale;
    newMode = nsSizeMode_Maximized;
  } else {
    if (mStealthMaximizeOnShow) {
      // The record of a maximize asked before the window was shown: forget it
      // and let the last request be the normal one, so that Mozilla's
      // SetSizeMode, which asks whether a request is in flight
      // (mSizeMode != mLastSizeModeRequest) and then deiconifies and presents
      // the window, finds none and keeps the hidden window hidden.
      mStealthMaximizeOnShow = false;
      mLastSizeModeRequest = nsSizeMode_Normal;
    }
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
  // ConfigureNotify that arrives later finds nothing to change. The size mode
  // is the new one before the listener is told the new size: the client area
  // it gets is the window minus the margin of the mode the window is in.
  mSizeMode = newMode;
  Resize(target, true);
  mClientArea.SizeTo(mLastSizeRequest);
  mClientArea.MoveTo(mLastMoveRequest);
  NotifyWindowMoved(mClientArea.TopLeft());
  DispatchResized();

  if (mWidgetListener) {
    mWidgetListener->SizeModeChanged(mSizeMode);
  }
  return true;
}

// The two moments the size mode of a window without a window manager is
// settled where Mozilla's code does not: nsWindow::Show (aMove false) applies a
// maximize that was asked before the window was shown, and nsWindow::Move
// (aMove true) leaves the maximized or fullscreen mode first, as the Windows
// widget does, since nobody else would restore the window the move is for.
void nsWindow::StealthDeferredSizeMode(bool aMove) {
  if (aMove) {
    if (!IsTopLevelWidget() || !widget::StealthGtkHasDeclaredFrame(this)) {
      return;
    }
    if (!mIsShown && mStealthMaximizeOnShow) {
      // A hidden window only has the record of a maximize (Windows records the
      // mode of a hidden window and shows nothing): forget it. SetSizeMode
      // would also present the window, before its size is settled.
      mStealthMaximizeOnShow = false;
      mLastSizeModeRequest = nsSizeMode_Normal;
    } else if (mSizeMode != nsSizeMode_Normal) {
      SetSizeMode(nsSizeMode_Normal);
    }
    return;
  }
  if (mIsShown && mStealthMaximizeOnShow) {
    mStealthMaximizeOnShow = false;
    if (mSizeMode == nsSizeMode_Normal) {
      StealthMaximizeWithoutWM(true);
    }
  }
}

// nsIWidget::PersistClientBounds: whether the sizes AppWindow stores and
// restores are client sizes, which GTK answers yes to. A window with a declared
// frame stores the window's own size, the outer size a Windows window has
// (GetBounds), so AppWindow's GetOuterToInner*Difference must be the frame's
// and not zero: ConvertWindowSize and SavePersistentAttributes then run as
// they do on Windows, and SizeShell no longer adds the margin to a size that
// already has it.
bool nsWindow::StealthPersistClientBounds() const {
  return !widget::StealthGtkHasDeclaredFrame(const_cast<nsWindow*>(this));
}
