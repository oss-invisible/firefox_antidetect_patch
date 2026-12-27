/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthContextRequest_h
#define mozilla_net_StealthContextRequest_h

#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/StaticPrefs_stealthfox.h"
#include "mozilla/intl/StealthSessionPrefs.h"
#include "mozilla/net/rust_helper.h"
#include "nsCOMPtr.h"
#include "nsCharSeparatedTokenizer.h"
#include "nsIChannel.h"
#include "nsIHttpChannel.h"
#include "nsILoadInfo.h"
#include "nsIPrincipal.h"
#include "nsString.h"

namespace mozilla::net {

// The entry "<userContextId> <aName><value>" of aEntries, the lines of
// stealthfox.requests.containers: whether the context has one, and its value,
// the bytes the pref holds (UTF-8).
inline bool StealthContextDeclaresIn(const nsACString& aEntries,
                                     uint32_t aUserContextId,
                                     const nsACString& aName,
                                     nsACString& aValue) {
  nsAutoCString start;
  start.AppendInt(aUserContextId);
  start.Append(' ');
  start.Append(aName);
  // Split, not a tokenizer: a tokenizer takes '\n' for white space to skip, and
  // does not end a token on it.
  for (const nsACString& line : aEntries.Split('\n')) {
    if (StringBeginsWith(line, start)) {
      aValue = Substring(line, start.Length());
      return true;
    }
  }
  return false;
}

// The same from the static mirror of the pref, a DataMutexString, read on any
// thread.
inline bool StealthContextDeclares(uint32_t aUserContextId,
                                   const nsACString& aName,
                                   nsACString& aValue) {
  nsCString entries;
  {
    auto declared = StaticPrefs::stealthfox_requests_containers();
    entries = *declared;
  }
  return StealthContextDeclaresIn(entries, aUserContextId, aName, aValue);
}

// Whether what aPrincipal does is a page's: a web or a null principal (a shared
// worker from a data: URL). No principal (the DoH request), the system one
// (updates, OCSP, Remote Settings) and an expanded one are the browser's.
inline bool StealthIsOfAPage(nsIPrincipal* aPrincipal) {
  return aPrincipal && !aPrincipal->IsSystemPrincipal() &&
         !aPrincipal->GetIsExpandedPrincipal();
}

// Whether a context has no network. Read from the pref and not from its static
// mirror, for a callback on the pref, which must not depend on which of the two
// callbacks runs first. Main thread only.
inline bool StealthContextIsOffline(uint32_t aUserContextId) {
  nsAutoCString entries;
  nsAutoCString value;
  (void)Preferences::GetCString("stealthfox.requests.containers", entries);
  return StealthContextDeclaresIn(entries, aUserContextId, "!offline"_ns,
                                  value) &&
         value.IsEmpty();
}

// The same for what a principal does, when it is a page's. Main thread only.
inline bool StealthIsOfAnOfflineContext(nsIPrincipal* aPrincipal,
                                        uint32_t aUserContextId) {
  return StealthIsOfAPage(aPrincipal) &&
         StealthContextIsOffline(aUserContextId);
}

// The user agent of a page of aPrincipal's context, for whoever reads it where
// Mozilla reads no BrowsingContext: the one the context declares, or Mozilla's.
inline nsCString StealthUserAgentOfThePage(nsIPrincipal* aPrincipal,
                                           const nsACString& aMozillas) {
  nsCString declared;
  if (StealthIsOfAPage(aPrincipal) &&
      StealthContextDeclares(
          aPrincipal->OriginAttributesRef().mUserContextId, "User-Agent: "_ns,
          declared)) {
    return declared;
  }
  return nsCString(aMozillas);
}

// The user_agent a report carries in its body is the one of the page or worker
// that reports, kept from when it registered its endpoints.
inline void StealthGiveTheReportItsUserAgent(nsIPrincipal* aPrincipal,
                                             nsACString& aUserAgent) {
  aUserAgent = StealthUserAgentOfThePage(aPrincipal, aUserAgent);
}

// A request the browser makes for a page carries the page's origin attributes,
// and of what their context declares for its pages: the language, the user
// agent, and whether it has a network. This is the one place that gives them:
// whoever makes such a request calls it, before the channel is opened, and sets
// none of them on its own. The request is the browser's own: the extra headers
// a client sets for a context or a page are not given to it.
//
// The context is the userContextId. Its language is its entry of
// stealthfox.language.containers; the other two are in
// stealthfox.requests.containers, which Juggler writes, one entry per line:
//   <userContextId> User-Agent: <value>
//   <userContextId> !offline
//       the context has no network: the channel is cancelled, so that
//       AsyncOpen fails.
// A line of any other shape is not read. A context with no entry keeps the
// headers the channel was made with.
inline void StealthGiveTheRequestItsContext(
    nsIChannel* aChannel, const dom::OriginAttributesDictionary& aContext) {
  const OriginAttributes context(aContext);
  nsCOMPtr<nsILoadInfo> loadInfo = aChannel->LoadInfo();
  (void)loadInfo->SetOriginAttributes(context);

  nsCOMPtr<nsIHttpChannel> http = do_QueryInterface(aChannel);
  if (!http) {
    return;
  }

  nsAutoCString language;
  {
    auto declared = StaticPrefs::stealthfox_language_containers();
    intl::ContainerLanguage(*declared, context.mUserContextId, language);
  }
  if (!language.IsEmpty()) {
    nsAutoCString prepared;
    if (NS_SUCCEEDED(rust_prepare_accept_languages(&language, &prepared))) {
      (void)http->SetRequestHeader("Accept-Language"_ns, prepared, false);
    }
  }

  nsCString value;
  if (StealthContextDeclares(context.mUserContextId, "!offline"_ns, value) &&
      value.IsEmpty()) {
    (void)aChannel->Cancel(NS_ERROR_OFFLINE);
  }
  if (StealthContextDeclares(context.mUserContextId, "User-Agent: "_ns,
                             value)) {
    (void)http->SetRequestHeader("User-Agent"_ns, value, false);
  }
}

}  // namespace mozilla::net

#endif  // mozilla_net_StealthContextRequest_h
