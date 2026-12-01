/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// TEMPORARY: see StealthFrameLogGtk.h. Removed before the series PR.

#include "StealthFrameLogGtk.h"

#include "mozilla/Logging.h"
#include "nsWindow.h"

namespace mozilla::widget {

static LazyLogModule sStealthFrameLog("StealthFrame");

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
           client.width, client.height, margin.top, margin.right,
           margin.bottom, margin.left, int(aWindow->SizeMode())));
}

}  // namespace mozilla::widget
