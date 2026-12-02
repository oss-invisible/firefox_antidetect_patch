/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_widget_StealthFrameLogGtk_h
#define mozilla_widget_StealthFrameLogGtk_h

// TEMPORARY. A MOZ_LOG module, "StealthFrame", that says what a real GTK window
// has for a frame when X configures it (the configure event, the window's
// bounds, client area and size mode), so that the next candidate confirms the
// declared frame is what the window reports. It is removed before the series
// PR: this file, StealthFrameLogGtk.cpp and the two lines of nsWindow.cpp that
// name it (the include and the call in nsWindow::OnShellConfigureEvent) are its
// whole extent, in one commit of their own. Included by nsWindow.cpp.
//
// Level Debug (the gate asks StealthFrame:4) adds, for a popup, what the select
// dropdown and the tooltip need to be told apart from retail by a run: the
// request nsWindow::NativeMoveResize receives and what GTK is asked, and the
// parent window's declared answers against its real GdkWindow origin.

#include <gdk/gdk.h>

#include "Units.h"

class nsWindow;

namespace mozilla::widget {

void StealthFrameLogConfigure(nsWindow* aWindow,
                              const GdkEventConfigure* aEvent);

// Level Debug, popups only: the request of NativeMoveResize (aFrameRect is the
// last move and size request, aMoveResize what is passed to GTK) and the terms
// of the window and of its top-level parent, declared and real.
void StealthFrameLogPopupRequest(nsWindow* aWindow, bool aMoved, bool aResized,
                                 const DesktopIntRect& aFrameRect,
                                 const GdkRectangle& aMoveResize,
                                 const DesktopIntMargin& aClientMargin);

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthFrameLogGtk_h
