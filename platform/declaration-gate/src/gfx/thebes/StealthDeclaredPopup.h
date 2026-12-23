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
 * What is declared about one window, kept on a CanonicalBrowsingContext (parent
 * process only). A popup, on the top of its tab: its position and its outer
 * size, device pixels, Nothing() until declared. A browser window, on its own
 * (chrome) context: whether it was restored from the maximized state.
 *
 * Its own header, with nothing but Units.h and Maybe.h: the member sits in
 * CanonicalBrowsingContext.h, which a great many files include.
 */
struct StealthDeclaredPopup {
  Maybe<LayoutDeviceIntPoint> mPosition;
  Maybe<LayoutDeviceIntSize> mOuterSize;
  // Set once the client has chosen a viewport: the browser window is the
  // restored one from then on, for every tab in it.
  bool mRestored = false;
  // Did the window show the compact bar when the client last chose a viewport?
  bool mWasCompact = false;
};

}  // namespace gfx
}  // namespace mozilla

#endif  // GFX_STEALTHDECLAREDPOPUP_H
