/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthTRRWarm.h"

#include "DNSUtils.h"
#include "StealthSessionResolver.h"
#include "StealthTRRRequest.h"
#include "TRRService.h"
#include "SpeculativeTransaction.h"
#include "TRRServiceChannel.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/StaticPrefs_network.h"
#include "mozilla/net/StealthTRRContext.h"
#include "nsCOMPtr.h"
#include "nsHttp.h"
#include "nsHttpConnectionInfo.h"
#include "nsHttpHandler.h"
#include "nsIChannel.h"
#include "nsIDNSService.h"
#include "nsIHttpChannel.h"
#include "nsIHttpChannelInternal.h"
#include "nsIInputStream.h"
#include "nsIInterfaceRequestor.h"
#include "nsIPropertyBag2.h"
#include "nsIRequest.h"
#include "nsISpeculativeConnect.h"
#include "nsIStreamListener.h"
#include "nsIEventTarget.h"
#include "nsIURI.h"
#include "nsIWritablePropertyBag2.h"
#include "nsNetUtil.h"
#include "nsQueryObject.h"
#include "nsString.h"
#include "nsThreadUtils.h"
#include "nsXULAppAPI.h"

namespace mozilla::net {

already_AddRefed<nsIEventTarget> StealthTRRWarmAccess::LookupTarget(TRRService* aService) { return aService->MainThreadOrTRRTarget(); }

nsresult StealthTRRWarmAccess::CreateDoHChannel(nsIURI* aUri, nsIChannel** aResult) { return DNSUtils::CreateChannelHelper(aUri, aResult); }

namespace {

// The mark of the channel that only warms the connection: a property of the channel (nsIWritablePropertyBag2 of HttpBaseChannel), no
// flag and no bit of Mozilla's numbered spaces. The gtest of the guard (TestStealthTRRWarm.cpp) writes the same name.
constexpr nsLiteralString kStealthTRRWarmOnly = u"trr.warm-connection-only"_ns;

// The listener of the channel that warms: nothing is asked of the server, so there is nothing to hear.
class StealthTRRWarmListener final : public nsIStreamListener {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER

 private:
  ~StealthTRRWarmListener() = default;
};

NS_IMPL_ISUPPORTS(StealthTRRWarmListener, nsIStreamListener, nsIRequestObserver)

NS_IMETHODIMP StealthTRRWarmListener::OnStartRequest(nsIRequest*) { return NS_OK; }

NS_IMETHODIMP StealthTRRWarmListener::OnDataAvailable(nsIRequest*, nsIInputStream*, uint64_t, uint32_t) { return NS_OK; }

NS_IMETHODIMP StealthTRRWarmListener::OnStopRequest(nsIRequest*, nsresult) { return NS_OK; }

// What the speculative connection of the warm is given as its callbacks: the limits it has with none (the ones of the handler), and
// the leave to connect to an address of the user's own network. The ban on those addresses (Bug 853423) keeps a page from making the
// browser reach into the network of the user; this connection is made by no page, it is the one the first lookup of the context makes
// (which no ban stops), so a proxy on a loopback or private address, or a DoH server given as such an address by the pref of its
// bootstrap, is connected as the lookup connects them.
class StealthTRRWarmOverride final : public nsIInterfaceRequestor, public nsISpeculativeConnectionOverrider {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIINTERFACEREQUESTOR
  NS_DECL_NSISPECULATIVECONNECTIONOVERRIDER

 private:
  ~StealthTRRWarmOverride() = default;
};

NS_IMPL_ADDREF(StealthTRRWarmOverride)
NS_IMPL_RELEASE(StealthTRRWarmOverride)
NS_INTERFACE_MAP_BEGIN(StealthTRRWarmOverride)
  NS_INTERFACE_MAP_ENTRY(nsIInterfaceRequestor)
  NS_INTERFACE_MAP_ENTRY(nsISpeculativeConnectionOverrider)
  NS_INTERFACE_MAP_ENTRY_AMBIGUOUS(nsISupports, nsIInterfaceRequestor)
NS_INTERFACE_MAP_END

NS_IMETHODIMP StealthTRRWarmOverride::GetInterface(const nsIID& aIid, void** aResult) {
  if (NS_SUCCEEDED(QueryInterface(aIid, aResult)) && *aResult) {
    return NS_OK;
  }
  return NS_ERROR_NO_INTERFACE;
}

NS_IMETHODIMP StealthTRRWarmOverride::GetParallelSpeculativeConnectLimit(uint32_t* aLimit) {
  *aLimit = gHttpHandler ? gHttpHandler->ParallelSpeculativeConnectLimit() : 0;
  return NS_OK;
}

NS_IMETHODIMP StealthTRRWarmOverride::GetIgnoreIdle(bool* aIgnoreIdle) {
  *aIgnoreIdle = false;
  return NS_OK;
}

NS_IMETHODIMP StealthTRRWarmOverride::GetAllow1918(bool* aAllow) {
  *aAllow = true;
  return NS_OK;
}

// 6d0c1b64-3f2e-4a4f-9b47-5e2c8f0a7d13
#define STEALTHTRRWARMTRANSACTION_IID \
  {0x6d0c1b64, 0x3f2e, 0x4a4f, {0x9b, 0x47, 0x5e, 0x2c, 0x8f, 0x0a, 0x7d, 0x13}}

// The speculative transaction of the warm: the mark the guard of the connection manager reads (StealthTRRWarmIsSpeculation). It is a plain
// SpeculativeTransaction that only has an IID of its own, as StealthTunnelSpeculation has (netwerk/protocol/http/StealthTunnelSpeculation.h), so
// the guard asks the transaction, on the socket thread, for its own type (do_QueryObject) and never asks the callbacks of a transaction, which may
// be Mozilla's and may hold objects of the main thread.
class StealthTRRWarmTransaction final : public SpeculativeTransaction {
 public:
  NS_DECL_ISUPPORTS_INHERITED
  NS_INLINE_DECL_STATIC_IID(STEALTHTRRWARMTRANSACTION_IID)

  StealthTRRWarmTransaction(nsHttpConnectionInfo* aConnInfo, nsIInterfaceRequestor* aCallbacks, uint32_t aCaps)
      : SpeculativeTransaction(aConnInfo, aCallbacks, aCaps) {}

 private:
  ~StealthTRRWarmTransaction() override = default;
};

NS_IMPL_ADDREF_INHERITED(StealthTRRWarmTransaction, NullHttpTransaction)
NS_IMPL_RELEASE_INHERITED(StealthTRRWarmTransaction, NullHttpTransaction)

NS_INTERFACE_MAP_BEGIN(StealthTRRWarmTransaction)
  NS_INTERFACE_MAP_ENTRY_CONCRETE(StealthTRRWarmTransaction)
NS_INTERFACE_MAP_END_INHERITING(NullHttpTransaction)

// What TRR::SendHTTPRequest gives the channel of a lookup, and only what the connection of that channel depends on (TRR.cpp:310-353):
//  - the context of the lookup in the load info of the channel (the hook StealthTRRApplyContext, called with the suffix of the lookup):
//    the proxy filter answers by it, and the attributes of the connection info are those of the load info;
//  - the load flag LOAD_ANONYMOUS, which makes the connection anonymous. The other load flags of the request (no cache, no URL
//    classifier) do not enter the connection info, and nothing between the opening of a service channel and its connection reads them;
//  - the request mode "TRR disabled", which is part of the key of the connection ([TRR:1]) and gives the name of the server the flags
//    that keep its own lookup from waiting for itself;
//  - the flag of the channel of the TRR service, which the proxy filter reads to give the DoH server the proxy info of the DoH server
//    and the connection info reads for the same.
// There is no SetConnectionInfo: for a context that is not the default one the connection info of the service is never used
// (StealthTRRConnInfoUsable), and the channel makes its own, as the channel of the lookup does.
void StealthWarmOnTheTRRThread(const nsCString& aUri, const nsCString& aOriginSuffix) {
  nsCOMPtr<nsIURI> uri;
  if (NS_FAILED(NS_NewURI(getter_AddRefs(uri), aUri))) {
    return;
  }
  nsCOMPtr<nsIChannel> channel;
  if (NS_FAILED(StealthTRRWarmAccess::CreateDoHChannel(uri, getter_AddRefs(channel))) || !channel) {
    return;
  }
  // Only the channel of the TRR thread carries the guard that turns it into a warm: any other class is not opened, it would send a
  // request.
  RefPtr<TRRServiceChannel> serviceChannel = do_QueryObject(channel);
  nsCOMPtr<nsIHttpChannel> httpChannel = do_QueryInterface(channel);
  nsCOMPtr<nsIHttpChannelInternal> internalChannel = do_QueryInterface(channel);
  nsCOMPtr<nsIWritablePropertyBag2> bag = do_QueryInterface(channel);
  if (!serviceChannel || !httpChannel || !internalChannel || !bag) {
    return;
  }
  nsresult rv = NS_OK;
  if (StealthTRRApplyContext(aOriginSuffix, channel, &rv)) {
    return;
  }
  if (NS_FAILED(channel->SetLoadFlags(nsIRequest::LOAD_ANONYMOUS)) || NS_FAILED(httpChannel->SetTRRMode(nsIRequest::TRR_DISABLED_MODE)) ||
      NS_FAILED(internalChannel->SetIsTRRServiceChannel(true)) || NS_FAILED(bag->SetPropertyAsBool(kStealthTRRWarmOnly, true))) {
    return;
  }
  RefPtr<StealthTRRWarmListener> listener = new StealthTRRWarmListener();
  (void)channel->AsyncOpen(listener);
}

}  // namespace

void StealthWarmTheDoHOfAContext(uint32_t aUserContextId) {
  MOZ_ASSERT(NS_IsMainThread());
  if (aUserContextId == 0 || !XRE_IsParentProcess()) {
    return;
  }
  TRRService* service = TRRService::Get();
  if (!service || StaticPrefs::network_trr_use_ohttp()) {
    return;
  }
  // The decision of the resolver for the lookup of a name of a page of this context (no flag of its own, so the name is not read).
  OriginAttributes attributes;
  attributes.mUserContextId = aUserContextId;
  if (!StealthLookupGoesToSessionDoH(""_ns, attributes, nsIDNSService::RESOLVE_DEFAULT_FLAGS)) {
    return;
  }
  nsAutoCString uri;
  service->GetURI(uri);
  nsCOMPtr<nsIEventTarget> target = StealthTRRWarmAccess::LookupTarget(service);
  // The lookups run on the main thread (the service has no thread, or has given it up): CreateChannelHelper would make an nsHttpChannel
  // there, with no guard, and opening it would send a request. Nothing is warmed.
  if (uri.IsEmpty() || !target || target->IsOnCurrentThread()) {
    return;
  }
  // The TLS of the connection needs the security service. The connection manager initialises it when a speculative connection is asked
  // on the main thread (nsHttpConnectionMgr::SpeculativeConnect); the guard asks from the thread of the lookups, so it is done here.
  net_EnsurePSMInit();

  nsAutoCString suffix;
  attributes.CreateSuffix(suffix);
  nsCString serverUri(uri);
  nsCString originSuffix(suffix);
  (void)target->Dispatch(NS_NewRunnableFunction("StealthWarmTheDoHOfAContext",
                                                [serverUri, originSuffix]() { StealthWarmOnTheTRRThread(serverUri, originSuffix); }),
                         NS_DISPATCH_NORMAL);
}

bool StealthTRRWarmConnect(nsIChannel* aChannel, nsHttpConnectionInfo* aConnInfo, uint32_t aCaps) {
  nsCOMPtr<nsIPropertyBag2> bag = do_QueryInterface(aChannel);
  bool marked = false;
  if (!bag || NS_FAILED(bag->HasKey(kStealthTRRWarmOnly, &marked)) || !marked) {
    return false;
  }
  // The speculative connection of the connection info the channel has finished and the caps it has: the manager gives it, through the
  // guard of DoSpeculativeConnectionInternal (StealthConnectSpeculationPending), the CONNECT of the tunnel of an HTTP or HTTPS proxy, and
  // makes the socket of a SOCKS proxy and drives its TLS, as for the connection of a page. The caps carry the request mode of the
  // channel, which the lookup of the proxy and of the server in the socket follow.
  // The transaction is made here, marked, and not by the manager: the guard knows the warm by the type of its transaction. Given a
  // transaction, the manager does not make its own, but gives it the same limits (nsHttpConnectionMgr::SpeculativeConnect, :575-580); the
  // caps it adds to the one it makes (:567-568) are added here, the ones it would have given.
  if (aConnInfo && gHttpHandler && gHttpHandler->Active()) {
    // The one object is the callbacks of the transaction and the overrider the manager reads the limits from; it is thread-safe, so it is
    // released on whichever thread lets go of the transaction, with no aggregation to move its release.
    RefPtr<StealthTRRWarmOverride> callbacks = new StealthTRRWarmOverride();
    uint32_t caps = aCaps | (aConnInfo->GetAnonymous() ? NS_HTTP_LOAD_ANONYMOUS : 0) | NS_HTTP_ERROR_SOFTLY;
    RefPtr<StealthTRRWarmTransaction> transaction = new StealthTRRWarmTransaction(aConnInfo, callbacks, caps);
    (void)gHttpHandler->SpeculativeConnect(aConnInfo, callbacks, aCaps, transaction);
  }
  return true;
}

bool StealthTRRWarmIsSpeculation(SpeculativeTransaction* aTransaction) {
  // The type of the transaction, nothing of its callbacks: they are Mozilla's for any other speculative connection, and asking them for an
  // interface touches what they hold, which may belong to the main thread. Any thread; no reference is kept.
  RefPtr<StealthTRRWarmTransaction> warm = do_QueryObject(aTransaction);
  return !!warm;
}

}  // namespace mozilla::net
