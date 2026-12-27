/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef NETWERK_PROTOCOL_HTTP_STEALTHLOADCONTEXT_H_
#define NETWERK_PROTOCOL_HTTP_STEALTHLOADCONTEXT_H_

#include "HttpBaseChannel.h"
#include "StealthLoadLanguage.h"
#include "mozilla/net/StealthContextRequest.h"
#include "nsHttp.h"
#include "nsHttpHeaderArray.h"
#include "nsHttpRequestHead.h"
#include "nsIHttpHeaderVisitor.h"
#include "nsILoadInfo.h"
#include "nsIPrincipal.h"
#include "nsString.h"

namespace mozilla::net {

// Looks for a User-Agent among the headers somebody wrote on a request. It
// lives on the stack of the one function below, and nothing else holds it.
class MOZ_STACK_CLASS StealthFindUserAgent final
    : public nsIHttpHeaderVisitor {
 public:
  NS_IMETHOD QueryInterface(REFNSIID aIID, void** aResult) override {
    const bool known = aIID.Equals(NS_GET_IID(nsIHttpHeaderVisitor)) ||
                       aIID.Equals(NS_GET_IID(nsISupports));
    *aResult = known ? static_cast<nsIHttpHeaderVisitor*>(this) : nullptr;
    return known ? NS_OK : NS_NOINTERFACE;
  }
  NS_IMETHOD_(MozExternalRefCountType) AddRef() override { return 1; }
  NS_IMETHOD_(MozExternalRefCountType) Release() override { return 1; }
  NS_IMETHOD VisitHeader(const nsACString& aHeader,
                         const nsACString&) override {
    mFound = mFound || aHeader.LowerCaseEqualsLiteral("user-agent");
    return NS_OK;
  }
  bool mFound = false;
};

// The user agent of a load, before Mozilla writes the one of its
// BrowsingContext. True when the request already carries a User-Agent somebody
// wrote on it (a page's fetch or XHR, or the one of a request the browser makes
// for a page): Mozilla's own is a default header, and in a retail Firefox a
// written one stays over it, so it stays over a declared one too.
//
// A load Mozilla gives no BrowsingContext (of a service worker or of a shared
// worker, the script of a service worker, the request a closing page leaves
// behind) would keep the session's user agent while its pages may have another:
// it is given the one declared for its context in
// stealthfox.requests.containers, the userContextId being that of the LoadInfo,
// set as Mozilla sets the one of a BrowsingContext. A load of the browser (no
// triggering principal, the system or an expanded one) and one of a context
// that declares none are left as they are.
inline bool StealthDeclareTheUserAgentOfTheLoad(HttpBaseChannel* aChannel) {
  StealthFindUserAgent written;
  (void)aChannel->VisitNonDefaultRequestHeaders(&written);
  // An empty value (a page's fetch or XHR) leaves the default header's variety,
  // so the visit does not see it: Mozilla's own is never empty.
  nsAutoCString current;
  const bool emptied =
      NS_SUCCEEDED(aChannel->GetRequestHeader("User-Agent"_ns, current)) &&
      current.IsEmpty();
  if (written.mFound || emptied) {
    return true;
  }
  nsCOMPtr<nsILoadInfo> loadInfo = aChannel->LoadInfo();
  RefPtr<dom::BrowsingContext> context;
  loadInfo->GetBrowsingContext(getter_AddRefs(context));
  nsIPrincipal* principal = loadInfo->TriggeringPrincipal();
  if (context || !StealthIsOfAPage(principal)) {
    return false;
  }
  nsCString userAgent;
  if (!StealthContextDeclares(
          loadInfo->GetOriginAttributes().mUserContextId, "User-Agent: "_ns,
          userAgent) ||
      !nsHttp::IsReasonableHeaderValue(userAgent)) {
    return false;
  }
  if (NS_SUCCEEDED(aChannel->GetRequestHead()->SetHeader(
          nsHttp::User_Agent, userAgent, false,
          nsHttpHeaderArray::eVarietyRequestEnforceDefault))) {
    (void)aChannel->SetIsUserAgentHeaderModified(true);
  }
  return false;
}

// Whether a load Mozilla gives no BrowsingContext is one of a context with no
// network. nsHttpChannel::IsForcedOffline asks the top BrowsingContext of a
// load, its own or the associated one; a load with neither takes the answer
// from its context, which says it in stealthfox.requests.containers,
// "<userContextId> !offline".
inline bool StealthIsOfflineForTheLoad(nsILoadInfo* aLoadInfo) {
  if (StealthLoadHasABrowsingContext(aLoadInfo) ||
      !StealthIsOfAPage(aLoadInfo->TriggeringPrincipal())) {
    return false;
  }
  nsCString value;
  return StealthContextDeclares(
             aLoadInfo->GetOriginAttributes().mUserContextId, "!offline"_ns,
             value) &&
         value.IsEmpty();
}

}  // namespace mozilla::net

#endif  // NETWERK_PROTOCOL_HTTP_STEALTHLOADCONTEXT_H_
