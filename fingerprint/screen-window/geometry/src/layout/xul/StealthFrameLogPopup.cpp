/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// TEMPORARY: see StealthFrameLogPopup.h. Removed before the series PR.

#include "StealthFrameLogPopup.h"

#include "mozilla/Logging.h"
#include "nsIWidget.h"
#include "nsPresContext.h"

namespace mozilla {

// TEMPORARY (row 7b, the origin of the select dropdown and the tooltip on GTK;
// removed with the proof). Module StealthFrame, level Debug: where the popup is
// anchored and placed, in CSS and device px, and what the root widget answers
// for the screen origin that the anchor is built on.
void StealthFrameLogPopupPosition(nsMenuPopupFrame* aFrame,
                                  const nsMenuPopupFrame::Rects& aRects,
                                  const nsRect& aScreenRect, int aAnchorType) {
  static LazyLogModule sLog("StealthFrame");
  if (!MOZ_LOG_TEST(sLog, LogLevel::Debug)) {
    return;
  }
  nsPresContext* pc = aFrame->PresContext();
  const int32_t a2d = pc->AppUnitsPerDevPixel();
  const double a2c = double(AppUnitsPerCSSPixel());
  auto dev = [&](nscoord aValue) { return double(aValue) / double(a2d); };
  auto css = [&](nscoord aValue) { return double(aValue) / a2c; };
  nsCOMPtr<nsIWidget> root = pc->GetRootWidget();
  LayoutDeviceIntPoint toScreen, clientOffset;
  LayoutDeviceIntRect bounds, screenBounds, client;
  if (root) {
    toScreen = root->WidgetToScreenOffset();
    clientOffset = root->GetClientOffset();
    bounds = root->GetBounds();
    screenBounds = root->GetScreenBounds();
    client = root->GetClientBounds();
  }
  const nsRect& anchor = aRects.mUntransformedAnchorRect;
  const nsRect& used = aRects.mUsedRect;
  MOZ_LOG(
      sLog, LogLevel::Debug,
      ("TEMP popup PerformMove: type=%d anchorType=%d anchored=%d state=%d "
       "a2d=%d dpr=%f anchorCss=(%f,%f,%f,%f) anchorDev=(%f,%f,%f,%f) "
       "usedCss=(%f,%f,%f,%f) usedDev=(%f,%f,%f,%f) "
       "mScreenRectDev=(%f,%f,%f,%f) rootWidget=%d "
       "rootWidgetToScreen=(%d,%d) rootClientOffset=(%d,%d) "
       "rootBounds=(%d,%d,%d,%d) rootScreenBounds=(%d,%d,%d,%d) "
       "rootClient=(%d,%d,%d,%d) hflip=%d vflip=%d",
       int(aFrame->GetPopupType()), aAnchorType, aFrame->IsAnchored() ? 1 : 0,
       int(aFrame->PopupState()), a2d,
       double(AppUnitsPerCSSPixel()) / double(a2d), css(anchor.x),
       css(anchor.y), css(anchor.width), css(anchor.height), dev(anchor.x),
       dev(anchor.y), dev(anchor.width), dev(anchor.height), css(used.x),
       css(used.y), css(used.width), css(used.height), dev(used.x),
       dev(used.y), dev(used.width), dev(used.height), dev(aScreenRect.x),
       dev(aScreenRect.y), dev(aScreenRect.width), dev(aScreenRect.height),
       root ? 1 : 0, toScreen.x.value, toScreen.y.value, clientOffset.x.value,
       clientOffset.y.value,
       bounds.x, bounds.y, bounds.width, bounds.height, screenBounds.x,
       screenBounds.y, screenBounds.width, screenBounds.height, client.x,
       client.y, client.width, client.height, aRects.mHFlip ? 1 : 0,
       aRects.mVFlip ? 1 : 0));
}

// TEMPORARY (row 7b, removed with the proof). Module StealthFrame, level Debug:
// the position the popup frame asks its widget for, against the client bounds
// the widget had.
void StealthFrameLogPopupWidgetMove(nsMenuPopupFrame* aFrame, nsIWidget* aWidget,
                                    const LayoutDeviceIntRect& aCur,
                                    const LayoutDeviceIntRect& aNew,
                                    const DesktopRect& aDeskRect,
                                    const DesktopToLayoutDeviceScale& aScale) {
  static LazyLogModule sLog("StealthFrame");
  if (!MOZ_LOG_TEST(sLog, LogLevel::Debug)) {
    return;
  }
  const LayoutDeviceIntPoint offset = aWidget->WidgetToScreenOffset();
  const LayoutDeviceIntRect screenBounds = aWidget->GetScreenBounds();
  MOZ_LOG(sLog, LogLevel::Debug,
          ("TEMP popup widget move: type=%d clientBoundsBefore=(%d,%d,%d,%d) "
           "requestedClient=(%d,%d,%d,%d) requestedDesktop=(%f,%f,%f,%f) "
           "desktopToDevice=%f widgetToScreenBefore=(%d,%d) "
           "screenBoundsBefore=(%d,%d,%d,%d)",
           int(aFrame->GetPopupType()), aCur.x, aCur.y, aCur.width,
           aCur.height, aNew.x, aNew.y, aNew.width, aNew.height, aDeskRect.x,
           aDeskRect.y, aDeskRect.width, aDeskRect.height, aScale.scale,
           offset.x.value, offset.y.value, screenBounds.x, screenBounds.y,
           screenBounds.width, screenBounds.height));
}

// TEMPORARY (row 7b, removed with the proof): what the widget answers after the
// move was requested.
void StealthFrameLogPopupWidgetMoved(nsMenuPopupFrame* aFrame,
                                     nsIWidget* aWidget) {
  static LazyLogModule sLog("StealthFrame");
  if (!MOZ_LOG_TEST(sLog, LogLevel::Debug)) {
    return;
  }
  const LayoutDeviceIntPoint offset = aWidget->WidgetToScreenOffset();
  const LayoutDeviceIntRect screenBounds = aWidget->GetScreenBounds();
  const LayoutDeviceIntRect client = aWidget->GetClientBounds();
  MOZ_LOG(sLog, LogLevel::Debug,
          ("TEMP popup widget moved: type=%d widgetToScreen=(%d,%d) "
           "screenBounds=(%d,%d,%d,%d) clientBounds=(%d,%d,%d,%d)",
           int(aFrame->GetPopupType()), offset.x.value, offset.y.value,
           screenBounds.x,
           screenBounds.y, screenBounds.width, screenBounds.height, client.x,
           client.y, client.width, client.height));
}

}  // namespace mozilla
