/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthSessionResolver.h"

#include "TRRService.h"
#include "StealthExitFamily.h"
#include "mozilla/Maybe.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/StaticPrefs_network.h"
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

nsIDNSService::DNSFlags StealthFlagsFollowSession(
    const nsACString& aHost, const OriginAttributes& aAttrs,
    nsIDNSService::DNSFlags aFlags) {
  TRRService* service = TRRService::Get();
  if (!service) {
    return aFlags;
  }
  nsAutoCString contexts;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    contexts = *declared;
  }
  // Only the DoH request itself asks for "TRR disabled" for the name of its
  // server, so any other request is not worth reading the server's URI for.
  const bool hostIsTRRServer =
      (aFlags & nsIDNSService::RESOLVE_TRR_MODE_MASK) ==
          nsIDNSService::RESOLVE_TRR_DISABLED_MODE &&
      HostIsTRRServer(service, aHost);
  return StealthResolverFlags(
      aFlags, StealthContextHasProxy(aAttrs.mUserContextId, contexts),
      hostIsTRRServer);
}

uint16_t StealthLookupFamily(uint16_t aAf, uint16_t aType, bool aExitHasIPv6) {
  // Every family but IPv4 becomes IPv4, the unspecified one and the IPv6 one of
  // the AAAA lookup of Happy Eyeballs (RESOLVE_DISABLE_IPV4): a lookup for IPv4
  // gives A records, and the AAAA request of Happy Eyeballs filters them to
  // nothing, as it does with the pref.
  if (!aExitHasIPv6 && aType == nsIDNSService::RESOLVE_TYPE_DEFAULT &&
      aAf != PR_AF_INET) {
    return PR_AF_INET;
  }
  return aAf;
}

void StealthApplySessionFlags(const nsACString& aHost,
                              const OriginAttributes& aAttrs, uint16_t aType,
                              nsIDNSService::DNSFlags* aFlags, uint16_t* aAf) {
  *aFlags = StealthFlagsFollowSession(aHost, aAttrs, *aFlags);
  // Only a standard lookup has a family to give, and the exit is read only
  // for the lookup that has one.
  if (aType == nsIDNSService::RESOLVE_TYPE_DEFAULT && *aAf != PR_AF_INET) {
    *aAf = StealthLookupFamily(*aAf, aType,
                               StealthContextHasIPv6(aAttrs.mUserContextId));
  }
}

bool StealthSessionShouldRetryTRR(nsIRequest::TRRMode aMode,
                                  bool aTrrServerEmpty, bool aContextHasProxy,
                                  int32_t aTrrAttempts,
                                  nsresult aFirstAttemptStatus,
                                  nsresult aChannelStatus,
                                  TRRSkippedReason aSkipReason) {
  // The lookup of the session, on its first attempt.
  if (aMode != nsIRequest::TRR_ONLY_MODE || !aTrrServerEmpty ||
      !aContextHasProxy || aTrrAttempts != 1) {
    return false;
  }
  // The name is resolved, even when one of the two TRR requests of a lookup
  // has its channel failed.
  if (NS_SUCCEEDED(aFirstAttemptStatus)) {
    return false;
  }
  // The DoH request got no answer from the server.
  if (NS_SUCCEEDED(aChannelStatus)) {
    return false;
  }
  // Authentication of the proxy is Mozilla's own retry, right after the hook.
  if (aChannelStatus == NS_ERROR_PROXY_UNAUTHORIZED ||
      aChannelStatus == NS_ERROR_PROXY_AUTHENTICATION_FAILED) {
    return false;
  }
  // A cancellation, and the timeout of the request, are not retried.
  if (aChannelStatus == NS_BINDING_ABORTED || aChannelStatus == NS_ERROR_ABORT ||
      aChannelStatus == NS_ERROR_NET_TIMEOUT_EXTERNAL ||
      aSkipReason == TRRSkippedReason::TRR_REQ_CANCELLED ||
      aSkipReason == TRRSkippedReason::TRR_TIMEOUT) {
    return false;
  }
  // The server answered: not asked again.
  switch (aSkipReason) {
    case TRRSkippedReason::TRR_NXDOMAIN:
    case TRRSkippedReason::TRR_NO_ANSWERS:
    case TRRSkippedReason::TRR_RCODE_FAIL:
    case TRRSkippedReason::TRR_DECODE_FAILED:
    case TRRSkippedReason::TRR_SERVER_RESPONSE_ERR:
      return false;
    default:
      return true;
  }
}

bool StealthSessionRetryTRR(nsIRequest::TRRMode aMode,
                            const nsACString& aTrrServer,
                            const nsACString& aOriginSuffix,
                            int32_t aTrrAttempts,
                            nsresult aFirstAttemptStatus,
                            TRRSkippedReason aFirstAttemptSkipReason,
                            nsresult aChannelStatus) {
  nsAutoCString contexts;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    contexts = *declared;
  }
  const Maybe<OriginAttributes> context =
      StealthTRRContextOfSuffix(aOriginSuffix);
  const uint32_t contextId = context ? context->mUserContextId : 0;
  return StealthSessionShouldRetryTRR(
      aMode, aTrrServer.IsEmpty(), StealthContextHasProxy(contextId, contexts),
      aTrrAttempts, aFirstAttemptStatus, aChannelStatus,
      aFirstAttemptSkipReason);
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
