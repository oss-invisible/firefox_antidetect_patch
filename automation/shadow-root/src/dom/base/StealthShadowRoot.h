/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_dom_StealthShadowRoot_h
#define mozilla_dom_StealthShadowRoot_h

#include "ExpandedPrincipal.h"
#include "StealthDeclarationGate.h"
#include "mozilla/Assertions.h"
#include "mozilla/BasePrincipal.h"
#include "mozilla/dom/Element.h"
#include "mozilla/dom/ShadowRoot.h"
#include "nsContentUtils.h"

namespace mozilla::dom {

/**
 * The answer of the `shadowRoot` getter where the spec hides the root: the
 * element has no shadow root or a closed one, and Element.cpp has already
 * tested that. The automation sandbox gets an author's closed root; everybody
 * else gets Mozilla's own answer (aMozilla, the `nullptr` of its line).
 *
 * The exception is here and not at the root's birth because the mode is a fact
 * the page declared and reads back: a root forced open would show in
 * root.mode, in !!el.shadowRoot and in getHTML().
 *
 * Juggler's isolated world is a Cu.Sandbox on an ExpandedPrincipal and a page
 * has a ContentPrincipal. The caller is the subject principal: the binding
 * calls the getter in the caller's realm, so the sandbox arrives as itself
 * through its Xray.
 *
 * It is inline on purpose: what content pays on a closed root against an
 * element with no root is readable from JS as a timing ratio. The principal is
 * read only when there is a root, and the test on it is one load and one
 * compare (not the virtual GetIsExpandedPrincipal()), before the UA-widget test
 * and the pref read, so content returns on it.
 *
 * With the engine off the answer is Mozilla's.
 */
inline ShadowRoot* StealthClosedShadowRootForBindings(const Element* aElement,
                                                      ShadowRoot* aMozilla) {
  ShadowRoot* shadowRoot = aElement->GetShadowRoot();
  if (!shadowRoot) {
    return aMozilla;
  }
  MOZ_ASSERT(shadowRoot->IsClosed());

  if (!BasePrincipal::Cast(nsContentUtils::SubjectPrincipal())
           ->Is<ExpandedPrincipal>()) {
    return aMozilla;
  }

  // Firefox's own controls (the calendar button of <input type=date>, the video
  // controls) live in closed UA-widget roots: the sandbox, which pierces shadow
  // roots, must not see engine internals as part of the page's DOM. Same guard
  // as Element::GetOpenOrClosedShadowRoot.
  if (shadowRoot->IsUAWidget()) {
    return aMozilla;
  }

  if (!mozilla::gfx::StealthEngineActive()) {
    return aMozilla;
  }
  return shadowRoot;
}

}  // namespace mozilla::dom

#endif  // mozilla_dom_StealthShadowRoot_h
