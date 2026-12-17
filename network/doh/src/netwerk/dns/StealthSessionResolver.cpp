/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthSessionResolver.h"

#include "StealthExitFamily.h"
#include "TRRQuery.h"
#include "TRRService.h"
#include "mozilla/Maybe.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/StaticPrefs_network.h"
#include "mozilla/net/DNS.h"
#include "mozilla/net/StealthTRRContext.h"
#include "nsCOMPtr.h"
#include "nsCharSeparatedTokenizer.h"
#include "nsILoadInfo.h"
#include "nsIProxyInfo.h"
#include "nsIRequest.h"
#include "nsIStandardURL.h"
#include "nsIURIMutator.h"
#include "nsIURI.h"
#include "nsNetCID.h"
#include "nsNetUtil.h"
#include "nsString.h"
#include "nsTArray.h"
#include "prnetdb.h"

namespace mozilla::net {

// A context id written in decimal digits: no sign, no leading zero ("0" alone
// is the default context), and small enough for 32 bits.
static bool ParseContextId(const nsACString& aToken, uint32_t* aId) {
  if (aToken.IsEmpty() || aToken.Length() > 10 ||
      (aToken.Length() > 1 && aToken[0] == '0')) {
    return false;
  }
  uint64_t id = 0;
  for (uint32_t i = 0; i < aToken.Length(); i++) {
    if (aToken[i] < '0' || aToken[i] > '9') {
      return false;
    }
    id = id * 10 + (aToken[i] - '0');
  }
  if (id > UINT32_MAX) {
    return false;
  }
  *aId = static_cast<uint32_t>(id);
  return true;
}

// Whitespace around a token is dropped, whitespace inside one is kept: "6 7"
// is one token, which is no id. aStarCounts: the token "*" matches every
// context.
static bool ListHasContext(uint32_t aUserContextId, const nsACString& aList,
                           bool aStarCounts) {
  for (const nsACString& token :
       nsCCharSeparatedTokenizer(aList, ',').ToRange()) {
    uint32_t id;
    if ((aStarCounts && token.EqualsLiteral("*")) ||
        (ParseContextId(token, &id) && id == aUserContextId)) {
      return true;
    }
  }
  return false;
}

bool StealthContextHasProxy(uint32_t aUserContextId, const nsACString& aList) {
  return ListHasContext(aUserContextId, aList, true);
}

bool StealthContextIsListed(uint32_t aUserContextId, const nsACString& aList) {
  return ListHasContext(aUserContextId, aList, false);
}

nsIDNSService::DNSFlags StealthResolverFlags(nsIDNSService::DNSFlags aFlags,
                                             bool aContextHasProxy,
                                             bool aHostIsTRRServer) {
  if (aHostIsTRRServer) {
    return aFlags;
  }
  // The request mode lives in two bits of the flags. The IDL names the value
  // "disabled" (RESOLVE_TRR_DISABLED_MODE); TRR_ONLY is 3, both bits, which is
  // also RESOLVE_TRR_MODE_MASK, so it is built from the request mode.
  const nsIDNSService::DNSFlags mode =
      aContextHasProxy
          ? nsIDNSService::GetFlagsFromTRRMode(nsIRequest::TRR_ONLY_MODE)
          : nsIDNSService::RESOLVE_TRR_DISABLED_MODE;
  return static_cast<nsIDNSService::DNSFlags>(
      (aFlags & ~nsIDNSService::RESOLVE_TRR_MODE_MASK) | mode);
}

// The host name of the DoH server, as TRRService::MaybeBootstrap reads it from
// the service's URI.
static bool HostIsTRRServer(TRRService* aService, const nsACString& aHost) {
  nsAutoCString uri;
  aService->GetURI(uri);
  if (uri.IsEmpty()) {
    return false;
  }
  nsCOMPtr<nsIURI> url;
  nsresult rv =
      NS_MutateURI(NS_STANDARDURLMUTATOR_CONTRACTID)
          .Apply(&nsIStandardURLMutator::Init, nsIStandardURL::URLTYPE_STANDARD,
                 443, uri, nullptr, nullptr, nullptr)
          .Finalize(url);
  if (NS_FAILED(rv) || !url) {
    return false;
  }
  nsAutoCString serverHost;
  return NS_SUCCEEDED(url->GetAsciiHost(serverHost)) &&
         aHost.Equals(serverHost, nsCaseInsensitiveCStringComparator);
}

// What the session does with a lookup. This is the one place that reads the
// pref and decides; the flags of the host resolver and the choice of the
// strategy of a channel both follow it.
enum class StealthLookupRoute {
  // Not the session's: there is no TRR service in this process. The flags stay.
  kNotOurs,
  // The name is the DoH server's own, asked for with "TRR disabled". The flags
  // stay.
  kTheDoHServer,
  // The context has a proxy: DoH only, through its proxy.
  kSessionDoH,
  // The context has none: the native resolver, as in retail.
  kNativeResolver,
};

static StealthLookupRoute RouteOfLookup(const nsACString& aHost,
                                        const OriginAttributes& aAttrs,
                                        nsIDNSService::DNSFlags aFlags) {
  TRRService* service = TRRService::Get();
  if (!service) {
    return StealthLookupRoute::kNotOurs;
  }
  nsAutoCString contexts;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    contexts = *declared;
  }
  // Only the DoH request itself asks for "TRR disabled" for the name of its
  // server, so any other request is not worth reading the server's URI for.
  if ((aFlags & nsIDNSService::RESOLVE_TRR_MODE_MASK) ==
          nsIDNSService::RESOLVE_TRR_DISABLED_MODE &&
      HostIsTRRServer(service, aHost)) {
    return StealthLookupRoute::kTheDoHServer;
  }
  return StealthContextHasProxy(aAttrs.mUserContextId, contexts)
             ? StealthLookupRoute::kSessionDoH
             : StealthLookupRoute::kNativeResolver;
}

bool StealthTrrServerNameGoesToTheExit(const nsACString& aHost,
                                       uint32_t aUserContextId) {
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  // The request of the DoH asks for the name of its server with "TRR disabled"
  // (the flags the resolver builds for a name not its own), and the one
  // decision of the route recognizes it.
  const StealthLookupRoute route = RouteOfLookup(
      aHost, attrs,
      StealthResolverFlags(nsIDNSService::RESOLVE_DEFAULT_FLAGS, false, false));
  return route == StealthLookupRoute::kTheDoHServer &&
         !StealthContextHasIPv4(aUserContextId);
}

nsIDNSService::DNSFlags StealthFlagsFollowSession(
    const nsACString& aHost, const OriginAttributes& aAttrs,
    nsIDNSService::DNSFlags aFlags) {
  const StealthLookupRoute route = RouteOfLookup(aHost, aAttrs, aFlags);
  if (route == StealthLookupRoute::kNotOurs ||
      route == StealthLookupRoute::kTheDoHServer) {
    return aFlags;
  }
  return StealthResolverFlags(aFlags, route == StealthLookupRoute::kSessionDoH,
                              false);
}

bool StealthLookupGoesToSessionDoH(const nsACString& aHost,
                                   const OriginAttributes& aAttrs,
                                   nsIDNSService::DNSFlags aFlags) {
  return RouteOfLookup(aHost, aAttrs, aFlags) ==
         StealthLookupRoute::kSessionDoH;
}

// The session never restricts the family of a lookup: aType and aAf are the
// contract of the two lines of hook and are neither read nor written here. Only
// the request mode is the session's. The gtest
// TestStealthSessionResolver.AStandardLookupOfAContextWithoutIPv6KeepsItsFamily
// protects this contract: it fails if the hook ever writes the family.
void StealthApplySessionFlags(const nsACString& aHost,
                              const OriginAttributes& aAttrs, uint16_t aType,
                              nsIDNSService::DNSFlags* aFlags, uint16_t* aAf) {
  *aFlags = StealthFlagsFollowSession(aHost, aAttrs, *aFlags);
}

// The reason is a connection failure that the server did not answer and the
// time did not cut short.
static bool IsRetriedConnectionFailure(TRRSkippedReason aReason) {
  return IsConnectionFailedTRRSkipReason(aReason) &&
         aReason != TRRSkippedReason::TRR_TIMEOUT &&
         aReason != TRRSkippedReason::TRR_NET_TIMEOUT &&
         aReason != TRRSkippedReason::TRR_SERVER_RESPONSE_ERR;
}

bool StealthSessionShouldRetryTRR(nsIRequest::TRRMode aMode,
                                  bool aTrrServerEmpty, bool aContextHasProxy,
                                  int32_t aTrrAttempts,
                                  nsresult aFirstAttemptStatus,
                                  nsresult aChannelStatus, uint16_t aAf,
                                  TRRSkippedReason aAReason,
                                  TRRSkippedReason aAAAAReason) {
  // The lookup of the session, on its first attempt.
  if (aMode != nsIRequest::TRR_ONLY_MODE || !aTrrServerEmpty ||
      !aContextHasProxy || aTrrAttempts != 1) {
    return false;
  }
  // A lookup that failed, and not for a name the server answered for.
  if (NS_SUCCEEDED(aFirstAttemptStatus) ||
      aFirstAttemptStatus == NS_ERROR_DEFINITIVE_UNKNOWN_HOST) {
    return false;
  }
  // Authentication of the proxy is Mozilla's own retry, right after the hook.
  if (aChannelStatus == NS_ERROR_PROXY_UNAUTHORIZED ||
      aChannelStatus == NS_ERROR_PROXY_AUTHENTICATION_FAILED) {
    return false;
  }
  // The reason that decides the lookup, by family, as TRRQuery decides it.
  switch (aAf) {
    case PR_AF_INET:
      return IsRetriedConnectionFailure(aAReason);
    case PR_AF_INET6:
      return IsRetriedConnectionFailure(aAAAAReason);
    case PR_AF_UNSPEC:
      return IsRetriedConnectionFailure(aAReason) ||
             IsRetriedConnectionFailure(aAAAAReason);
    default:
      return false;
  }
}

void StealthTRRQueryReasons(DataMutex<RefPtr<TRRQuery>>& aQuery,
                            TRRSkippedReason* aAReason,
                            TRRSkippedReason* aAAAAReason) {
  *aAReason = TRRSkippedReason::TRR_UNSET;
  *aAAAAReason = TRRSkippedReason::TRR_UNSET;
  auto query = aQuery.Lock();
  if (query.ref()) {
    *aAReason = query.ref()->mTRRAFailReason;
    *aAAAAReason = query.ref()->mTRRAAAAFailReason;
  }
}

Maybe<uint32_t> StealthSessionContextOfLookup(nsIRequest::TRRMode aMode,
                                              const nsACString& aTrrServer,
                                              const nsACString& aOriginSuffix) {
  if (aMode != nsIRequest::TRR_ONLY_MODE || !aTrrServer.IsEmpty()) {
    return Nothing();
  }
  nsAutoCString contexts;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    contexts = *declared;
  }
  const Maybe<OriginAttributes> context =
      StealthTRRContextOfSuffix(aOriginSuffix);
  const uint32_t contextId = context ? context->mUserContextId : 0;
  if (!StealthContextHasProxy(contextId, contexts)) {
    return Nothing();
  }
  return Some(contextId);
}

already_AddRefed<AddrInfo> StealthSessionOrderOfTheExit(
    nsIRequest::TRRMode aMode, const nsACString& aTrrServer,
    const nsACString& aOriginSuffix, AddrInfo* aInfo) {
  RefPtr<AddrInfo> same(aInfo);
  if (!aInfo || aInfo->Addresses().Length() < 2) {
    return same.forget();
  }
  const Maybe<uint32_t> context =
      StealthSessionContextOfLookup(aMode, aTrrServer, aOriginSuffix);
  if (!context) {
    return same.forget();
  }
  const bool hasIPv4 = StealthContextHasIPv4(*context);
  const bool hasIPv6 = StealthContextHasIPv6(*context);
  if (hasIPv4 && hasIPv6) {
    return same.forget();
  }
  nsTArray<NetAddr> ordered;
  if (!StealthExitFamilyFirst(aInfo->Addresses(), hasIPv4, hasIPv6, &ordered)) {
    return same.forget();
  }
  auto builder = aInfo->Build();
  builder.SetAddresses(std::move(ordered));
  return builder.Finish();
}

bool StealthSessionRetryTRR(nsIRequest::TRRMode aMode,
                            const nsACString& aTrrServer,
                            const nsACString& aOriginSuffix,
                            int32_t aTrrAttempts, uint16_t aAf,
                            DataMutex<RefPtr<TRRQuery>>& aQuery,
                            nsresult aFirstAttemptStatus,
                            nsresult aChannelStatus) {
  const Maybe<uint32_t> context =
      StealthSessionContextOfLookup(aMode, aTrrServer, aOriginSuffix);
  TRRSkippedReason reasonA;
  TRRSkippedReason reasonAAAA;
  StealthTRRQueryReasons(aQuery, &reasonA, &reasonAAAA);
  return StealthSessionShouldRetryTRR(aMode, aTrrServer.IsEmpty(),
                                      context.isSome(), aTrrAttempts,
                                      aFirstAttemptStatus, aChannelStatus, aAf,
                                      reasonA, reasonAAAA);
}

bool StealthProxyIsMandatory(bool aIsTRRServiceChannel, uint32_t aUserContextId,
                             const nsACString& aContextsWithProxy) {
  return aIsTRRServiceChannel ||
         StealthContextHasProxy(aUserContextId, aContextsWithProxy);
}

bool StealthProxyIsMandatory(bool aIsTRRServiceChannel, nsILoadInfo* aLoadInfo) {
  if (aIsTRRServiceChannel) {
    return true;
  }
  nsAutoCString contexts;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    contexts = *declared;
  }
  // A load info is always there for a channel; a missing one is the default
  // context, which the list answers for ("*" or "0").
  return StealthProxyIsMandatory(
      false, aLoadInfo ? aLoadInfo->GetOriginAttributes().mUserContextId : 0,
      contexts);
}

bool StealthTRRProxyAnswerRefused(nsIProxyInfo* aProxyInfo) {
  if (!aProxyInfo) {
    return true;
  }
  nsAutoCString type;
  return NS_FAILED(aProxyInfo->GetType(type)) || type.EqualsLiteral("direct");
}

nsresult StealthTRRProxyAnswer(nsresult aStatus, nsIProxyInfo* aProxyInfo,
                               bool aIsTRRServiceChannel) {
  if (NS_SUCCEEDED(aStatus) && aIsTRRServiceChannel &&
      StealthTRRProxyAnswerRefused(aProxyInfo)) {
    return NS_ERROR_PROXY_CONNECTION_REFUSED;
  }
  return aStatus;
}

}  // namespace mozilla::net
