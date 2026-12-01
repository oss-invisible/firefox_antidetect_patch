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

#include <gdk/gdk.h>

class nsWindow;

namespace mozilla::widget {

void StealthFrameLogConfigure(nsWindow* aWindow,
                              const GdkEventConfigure* aEvent);

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthFrameLogGtk_h
