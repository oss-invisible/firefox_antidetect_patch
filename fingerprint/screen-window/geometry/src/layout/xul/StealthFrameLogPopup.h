/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_StealthFrameLogPopup_h
#define mozilla_StealthFrameLogPopup_h

// TEMPORARY, removed before the series PR with StealthFrameLogGtk.{h,cpp}.
// Module StealthFrame at level Debug (the gate asks StealthFrame:4): where an
// XUL popup (the select dropdown, the tooltip) is anchored and placed, and
// what its widget is asked and answers. Logging only. Included by
// nsMenuPopupFrame.cpp and nsXULPopupManager.cpp.

#include "Units.h"
#include "nsMenuPopupFrame.h"

class nsIWidget;

namespace mozilla {

void StealthFrameLogPopupPosition(nsMenuPopupFrame* aFrame,
                                  const nsMenuPopupFrame::Rects& aRects,
                                  const nsRect& aScreenRect, int aAnchorType);

void StealthFrameLogPopupWidgetMove(nsMenuPopupFrame* aFrame, nsIWidget* aWidget,
                                    const LayoutDeviceIntRect& aCur,
                                    const LayoutDeviceIntRect& aNew,
                                    const DesktopRect& aDeskRect,
                                    const DesktopToLayoutDeviceScale& aScale);

void StealthFrameLogPopupWidgetMoved(nsMenuPopupFrame* aFrame,
                                     nsIWidget* aWidget);

}  // namespace mozilla

#endif  // mozilla_StealthFrameLogPopup_h
