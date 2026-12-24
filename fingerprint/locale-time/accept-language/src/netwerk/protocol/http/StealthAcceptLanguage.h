/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_
#define NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_

#include "mozilla/Assertions.h"
#include "nsString.h"

namespace mozilla::net {

// Mozilla's, static in nsHttpHandler.cpp: what intl.accept_languages goes
// through before it is sent. Declared here for the one includer of this header,
// nsHttpHandler.cpp, where the definition is: do not include it elsewhere.
static nsresult PrepareAcceptLanguages(const char* i_AcceptLanguages,
                                       nsACString& o_AcceptLanguages);

// The Accept-Language value of a request whose BrowsingContext has a
// languageOverride. The override is a language LIST here, not one tag
// (navigator.languages is split from it), so it is prepared as
// intl.accept_languages is: a request with a BrowsingContext and one without it
// say the same bytes. A single tag prepares to itself. An override that
// prepares to an empty string gives an empty value, which
// nsHttpHeaderArray::SetHeader discards without adding a header.
inline nsAutoCString StealthPrepareAcceptLanguages(const char* aLanguages) {
  nsAutoCString prepared;
  nsresult rv = PrepareAcceptLanguages(aLanguages, prepared);
  MOZ_ASSERT(NS_SUCCEEDED(rv));
  (void)rv;
  return prepared;
}

}  // namespace mozilla::net

#endif  // NETWERK_PROTOCOL_HTTP_STEALTHACCEPTLANGUAGE_H_
