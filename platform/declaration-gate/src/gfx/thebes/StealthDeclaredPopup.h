/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef GFX_STEALTHDECLAREDPOPUP_H
#define GFX_STEALTHDECLAREDPOPUP_H

#include "Units.h"
#include "mozilla/Maybe.h"

namespace mozilla {
namespace gfx {

/**
 * What is declared about one window, kept for the id of its browsing context
 * (parent process only). A popup, under the top of its tab: its position and
 * its outer size, device pixels, Nothing() until declared, or that it is still
 * the maximized window it was born as. A browser window,
 * under its own (chrome) context: whether it was restored from the maximized
 * state.
 */
struct StealthDeclaredPopup {
  Maybe<LayoutDeviceIntPoint> mPosition;
  Maybe<LayoutDeviceIntSize> mOuterSize;
  // A popup born maximized that nothing has moved or sized since: its window is
  // the declared maximized one, whatever mPosition and mOuterSize hold.
  bool mMaximized = false;
  // Set once a viewport the client chose has resized the browser window: it is
  // the restored one from then on, for every tab in it.
  bool mRestored = false;
  // Did the window show the compact bar when such a viewport last resized it?
  bool mWasCompact = false;
};

// What is declared under a context's id: the default when nothing is kept.
StealthDeclaredPopup StealthPopupOfContext(uint64_t aContextId);

// Keeps aPopup under a context's id until that context is discarded. A context
// already discarded keeps nothing.
void StealthKeepPopup(uint64_t aContextId, const StealthDeclaredPopup& aPopup);

}  // namespace gfx
}  // namespace mozilla

#endif  // GFX_STEALTHDECLAREDPOPUP_H
