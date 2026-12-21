/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_
#define NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_

#include "MainThreadUtils.h"
#include "mozilla/Assertions.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/dom/StealthSessionDeclaration.h"
#include "mozilla/net/rust_helper.h"
#include "nsILoadInfo.h"
#include "nsIPrincipal.h"
#include "nsString.h"

namespace mozilla::net {

// The Accept-Language value of a request whose BrowsingContext has a
// languageOverride. The override is a language LIST here, not one tag:
// `juggler.locale.override` seeds the field with the same list the launcher
// writes to intl.accept_languages ("it-IT, it, en-US, en"), because
// navigator.languages is split from it. Sent as it is, that list went out raw
// (spaces, no q-values) on every request that has a BrowsingContext, while
// requests without one (worker fetches, service workers) took Mozilla's
// intl.accept_languages path and sent the prepared form: two different
// headers in one session, and only the second is what Firefox sends. The list
// is prepared here by the same Rust helper that prepares
// intl.accept_languages (Mozilla's static PrepareAcceptLanguages is those
// three lines: a null check, a string, the call), so a list sends exactly what
// Firefox sends for it. A single tag ("de-DE") prepares to itself.
//
// An override that prepares to an empty string gives an empty value, which
// nsHttpHeaderArray::SetHeader discards without adding a header.
inline nsAutoCString StealthPrepareAcceptLanguages(const char* aLanguages) {
  nsAutoCString prepared;
  if (!aLanguages) {
    return prepared;
  }
  const nsAutoCString languages(aLanguages);
  // Always NS_OK: rust_prepare_accept_languages has no failing path.
  nsresult rv = rust_prepare_accept_languages(&languages, &prepared);
  MOZ_ASSERT(NS_SUCCEEDED(rv));
  (void)rv;
  return prepared;
}

// The languageOverride of a request that has no BrowsingContext, which
// HttpBaseChannel::Init asks for by the BrowsingContext of its LoadInfo, and
// finds none for: a request of a service worker or of a shared worker (the
// worker has no owner document, and its AssociatedBrowsingContextID is 0), the
// request for the script of a service worker (made in the parent, with none).
// Those requests went out with the session's list, while the worker's own
// navigator.languages and Intl take the language of its context
// (StealthWorkerDeclaration): in a context whose pages say de-DE inside a
// session that says it-IT, a server saw the worker ask in it-IT and the page
// and the worker's navigator say de-DE.
//
// The language is read where the service worker reads it, by the same function
// (dom::GetAgreedContextDeclaration): the language on which the live top pages
// of the request's context, its userContextId and privateBrowsingId, agree.
// aMozillaLanguage is the value Mozilla has for the request with no context
// (an empty string); it comes back when nothing is agreed, so Mozilla's path
// (the session's intl.accept_languages) stands:
//  - no page of the context is alive, or its pages disagree, or none of them
//    declares a language of its own;
//  - the request is not a web principal's (the system's, an expanded
//    principal's, none): updates, OCSP and Remote Settings are the browser's
//    and carry the session's; and the DoH request's LoadInfo has no principal;
//  - the thread is not the main one, where a BrowsingContext's fields are not
//    read.
// A language that is agreed is prepared by AddStandardRequestHeaders as the
// override of a request with a BrowsingContext is, so a request with and a
// request without one say the same bytes in the same context.
inline nsCString StealthLanguageOfALoadWithNoContext(
    nsILoadInfo* aLoadInfo, const nsCString& aMozillaLanguage) {
  if (!NS_IsMainThread() || !aLoadInfo) {
    return aMozillaLanguage;
  }
  nsIPrincipal* principal = aLoadInfo->TriggeringPrincipal();
  if (!principal || !principal->GetIsContentPrincipal()) {
    return aMozillaLanguage;
  }
  const OriginAttributes attrs = aLoadInfo->GetOriginAttributes();
  nsCString language;
  nsAutoString zone;  // the zone is for the worker's clock, not for a header
  dom::GetAgreedContextDeclaration(attrs, language, zone);
  if (language.IsEmpty()) {
    return aMozillaLanguage;
  }
  return language;
}

}  // namespace mozilla::net

#endif  // NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_
