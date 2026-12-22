/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_
#define NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_

#include "mozilla/Assertions.h"
#include "mozilla/BasePrincipal.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/StaticPrefs_stealthfox.h"
#include "mozilla/intl/StealthSessionPrefs.h"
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
// finds none for: a request of a service worker or of a shared worker, the
// request for the script of a service worker, the request a closing page leaves
// behind. Without this they carry the session's list, while the context they
// belong to may have a language of its own (its pages, and its workers'
// navigator.languages, say that one).
//
// The language of a context is declared in stealthfox.language.containers
// (userContextId to list), which is there whether or not a page of the context
// is alive; the request's context is the userContextId of its LoadInfo.
// aMozillaLanguage is the value Mozilla has for a request with no context (an
// empty string); it comes back, so that the session's intl.accept_languages
// stands, when:
//  - the context has no entry in the map;
//  - the request is the browser's: no triggering principal (the DoH request),
//    the system principal (updates, OCSP, Remote Settings) or an expanded one.
// A null principal is a page's (a shared worker from a data: URL) and is read
// as a web one. The list is prepared by AddStandardRequestHeaders as the
// override of a request with a BrowsingContext is, so a request with and a
// request without one say the same bytes in the same context. The pref is a
// DataMutexString, read on any thread.
inline nsCString StealthLanguageOfALoadWithNoContext(
    nsILoadInfo* aLoadInfo, const nsCString& aMozillaLanguage) {
  if (!aLoadInfo) {
    return aMozillaLanguage;
  }
  nsIPrincipal* principal = aLoadInfo->TriggeringPrincipal();
  if (!principal || principal->IsSystemPrincipal() ||
      principal->GetIsExpandedPrincipal()) {
    return aMozillaLanguage;
  }
  nsCString language;
  auto declared = StaticPrefs::stealthfox_language_containers();
  if (!intl::ContainerLanguage(
          *declared, aLoadInfo->GetOriginAttributes().mUserContextId,
          language)) {
    return aMozillaLanguage;
  }
  return language;
}

}  // namespace mozilla::net

#endif  // NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_
