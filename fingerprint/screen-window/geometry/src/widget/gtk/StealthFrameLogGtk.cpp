/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// TEMPORARY: see StealthFrameLogGtk.h. Removed before the series PR.

#include "StealthFrameLogGtk.h"

#include "StealthFrameGtk.h"
#include "mozilla/Logging.h"
#include "nsWindow.h"

namespace mozilla::widget {

static LazyLogModule sStealthFrameLog("StealthFrame");

// The terms of one window that a popup's position is built from: the declared
// answers (bounds, client bounds, client offset, widget-to-screen offset, the
// normal size mode margin) and the real GdkWindow (its origin, its frame's
// origin, its scale).
static void LogWindowTerms(const char* aWhat, nsWindow* aWindow) {
  if (!aWindow) {
    MOZ_LOG(sStealthFrameLog, LogLevel::Debug, ("TEMP popup %s: none", aWhat));
    return;
  }
  const LayoutDeviceIntRect bounds = aWindow->GetBounds();
  const LayoutDeviceIntRect screenBounds = aWindow->GetScreenBounds();
  const LayoutDeviceIntRect client = aWindow->GetClientBounds();
  const LayoutDeviceIntPoint clientOffset = aWindow->GetClientOffset();
  const LayoutDeviceIntPoint toScreen = aWindow->WidgetToScreenOffset();
  const LayoutDeviceIntMargin margin =
      aWindow->NormalSizeModeClientToWindowMargin();
  gint originX = 0, originY = 0, rootX = 0, rootY = 0, scale = 0;
  GdkWindow* gdkWindow = aWindow->GetGdkWindow();
  if (gdkWindow) {
    gdk_window_get_origin(gdkWindow, &originX, &originY);
    gdk_window_get_root_origin(gdkWindow, &rootX, &rootY);
    scale = gdk_window_get_scale_factor(gdkWindow);
  }
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP popup %s: popup=%d declaredFrame=%d bounds=(%d,%d,%d,%d) "
           "screenBounds=(%d,%d,%d,%d) client=(%d,%d,%d,%d) "
           "clientOffset=(%d,%d) widgetToScreen=(%d,%d) "
           "normalMargin=(t%d,r%d,b%d,l%d) gdkOrigin=(%d,%d) "
           "gdkRootOrigin=(%d,%d) gdkScale=%d haveGdkWindow=%d desktopToDevice=%f",
           aWhat, aWindow->IsPopup() ? 1 : 0,
           StealthGtkHasDeclaredFrame(aWindow) ? 1 : 0, bounds.x, bounds.y,
           bounds.width, bounds.height, screenBounds.x, screenBounds.y,
           screenBounds.width, screenBounds.height, client.x, client.y,
           client.width, client.height, clientOffset.x.value,
           clientOffset.y.value, toScreen.x.value, toScreen.y.value,
           margin.top.value, margin.right.value, margin.bottom.value,
           margin.left.value, originX, originY, rootX, rootY, scale,
           gdkWindow ? 1 : 0, aWindow->GetDesktopToDeviceScale().scale));
}

static nsWindow* ParentOf(nsWindow* aWindow) {
  nsIWidget* top = aWindow->GetTopLevelWidget();
  return top && top != aWindow ? static_cast<nsWindow*>(top) : nullptr;
}

void StealthFrameLogPopupRequest(nsWindow* aWindow, bool aMoved, bool aResized,
                                 const DesktopIntRect& aFrameRect,
                                 const GdkRectangle& aMoveResize,
                                 const DesktopIntMargin& aClientMargin) {
  if (!aWindow->IsPopup() || !MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    return;
  }
  MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
          ("TEMP popup NativeMoveResize: moved=%d resized=%d "
           "requestedFrame=(%d,%d,%d,%d) clientMargin=(t%d,r%d,b%d,l%d) "
           "toGtk=(%d,%d,%d,%d)",
           aMoved, aResized, int(aFrameRect.x), int(aFrameRect.y),
           int(aFrameRect.width), int(aFrameRect.height),
           int(aClientMargin.top), int(aClientMargin.right),
           int(aClientMargin.bottom), int(aClientMargin.left), aMoveResize.x,
           aMoveResize.y, aMoveResize.width, aMoveResize.height));
  LogWindowTerms("self", aWindow);
  LogWindowTerms("parent", ParentOf(aWindow));
}

void StealthFrameLogConfigure(nsWindow* aWindow,
                              const GdkEventConfigure* aEvent) {
  if (!MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Info)) {
    return;
  }
  const LayoutDeviceIntRect bounds = aWindow->GetBounds();
  const LayoutDeviceIntRect client = aWindow->GetClientBounds();
  const LayoutDeviceIntMargin margin =
      aWindow->NormalSizeModeClientToWindowMargin();
  MOZ_LOG(sStealthFrameLog, LogLevel::Info,
          ("Configure event=(%d,%d,%d,%d) bounds=(%d,%d,%d,%d) "
           "client=(%d,%d,%d,%d) margin=(%d,%d,%d,%d) sizeMode=%d",
           aEvent->x, aEvent->y, aEvent->width, aEvent->height, bounds.x,
           bounds.y, bounds.width, bounds.height, client.x, client.y,
           client.width, client.height, margin.top.value, margin.right.value,
           margin.bottom.value, margin.left.value, int(aWindow->SizeMode())));
  if (aWindow->IsPopup() && MOZ_LOG_TEST(sStealthFrameLog, LogLevel::Debug)) {
    // What the popup got: the event is the position X gave the popup, against
    // what was requested (the NativeMoveResize line just above, same popup).
    MOZ_LOG(sStealthFrameLog, LogLevel::Debug,
            ("TEMP popup Configure got=(%d,%d,%d,%d)", aEvent->x, aEvent->y,
             aEvent->width, aEvent->height));
    LogWindowTerms("self after configure", aWindow);
    LogWindowTerms("parent after configure", ParentOf(aWindow));
  }
}

}  // namespace mozilla::widget
