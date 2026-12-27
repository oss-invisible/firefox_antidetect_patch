/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_dom_StealthWindowOffline_h
#define mozilla_dom_StealthWindowOffline_h

#include "mozilla/dom/BrowsingContext.h"
#include "nsGlobalWindowInner.h"
#include "nsPIDOMWindowInlines.h"

namespace mozilla::dom {

// The state a window is born in, aIsOffline being the network's. A window of a
// context with no network (BrowsingContext::ForceOffline of its top context) is
// born offline, so it hears "online" when the context has a network again.
inline bool StealthWindowWasOffline(nsGlobalWindowInner* aWindow,
                                    bool aIsOffline) {
  BrowsingContext* context = aWindow->GetBrowsingContext();
  return aIsOffline || (context && context->Top()->GetForceOffline());
}

}  // namespace mozilla::dom

#endif  // mozilla_dom_StealthWindowOffline_h
