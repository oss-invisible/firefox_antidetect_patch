/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh)
//
// A container that Juggler removes leaves nothing behind in the network. ContextualIdentityService emits
// "contextual-identity-deleted" with the subject {wrappedJSObject: {userContextId, name, icon, color}} when the container is
// removed, and StealthSessionClosedObserve (netwerk/dns/StealthSessionResolver.h) hears it: the container is marked removed, the
// lookups it has in the resolvers end, and its connection entries in the connection manager end (active, idle and tunnelled
// connections closed, pending transactions cancelled, connection attempts closed). A DoH request of the container does not
// start, a proxy answer that arrives after the event does not connect, and its lookup is not retried.
//
// The event is the one the service emits: a JS object made in a privileged scope, wrapped as an nsISupports and passed to
// nsIObserverService::NotifyObservers. Every test uses its own container ids (91xx): the mark of a removed container is never
// taken out, so a container that another test of the process uses must not be removed here.
//
// Every test calls what the old code has too (the observer service, StealthTRRApplyContext, StealthSessionRetryTRR,
// StealthTRRServiceOnProxyAnswer, the connection manager's own GetConnectionData), so the file builds on the old code. On the old
// code the event reaches nobody, and the first assertion after it fails: the request of the removed container starts, its
// lookup is retried, its proxy answer connects, and its connection is still there.
//
// Every wait is an event: the round trip on the socket thread is a runnable that the thread runs after the one the observer
// put there, and the test spins until it has come back.

#include "StealthSessionResolver.h"
#include "StealthTRRRequest.h"
#include "TRR.h"
#include "TRRLoadInfo.h"
#include "TRRQuery.h"
#include "gtest/gtest.h"
#include "jsapi.h"
#include "js/PropertyAndElement.h"
#include "js/RootingAPI.h"
#include "js/Value.h"
#include "mozilla/Atomics.h"
#include "mozilla/DataMutex.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/Services.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/dom/ScriptSettings.h"
#include "mozilla/net/DashboardTypes.h"
#include "mozilla/net/StealthTRRContext.h"
#include "nsCOMPtr.h"
#include "nsContentUtils.h"
#include "nsHttpConnectionInfo.h"
#include "nsHttpConnectionMgr.h"
#include "nsHttpHandler.h"
#include "nsIChannel.h"
#include "nsIContentPolicy.h"
#include "nsIDNSService.h"
#include "nsIEventTarget.h"
#include "nsILoadInfo.h"
#include "nsIObserverService.h"
#include "nsIProtocolHandler.h"
#include "nsIProtocolProxyService.h"
#include "nsIProxyInfo.h"
#include "nsIRequest.h"
#include "nsISocketTransportService.h"
#include "nsIXPConnect.h"
#include "nsNetCID.h"
#include "nsNetUtil.h"
#include "nsProxyInfo.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"
#include "nsThreadUtils.h"
#include "prio.h"
#include "prnetdb.h"
#include "xpcpublic.h"

using namespace mozilla;
using namespace mozilla::net;

namespace {

// The DNS service makes the resolver, and the resolver hands itself to the observer of the removed containers when it starts: a
// test that asserts what the event did asserts first that the service exists.
bool StartTheResolver() {
  nsCOMPtr<nsIDNSService> dns = do_GetService(NS_DNSSERVICE_CONTRACTID);
  EXPECT_TRUE(dns) << "no DNS service";
  return !!dns;
}

// The event of ContextualIdentityService.remove (getIdentityObserverOutput and the notification after it), made in a
// privileged scope as the service makes it.
bool ContainerRemoved(uint32_t aUserContextId) {
  dom::AutoJSAPI jsapi;
  if (!jsapi.Init(xpc::PrivilegedJunkScope())) {
    ADD_FAILURE() << "no privileged scope";
    return false;
  }
  JSContext* cx = jsapi.cx();
  JS::Rooted<JSObject*> identity(cx, JS_NewPlainObject(cx));
  JS::Rooted<JSObject*> output(cx, JS_NewPlainObject(cx));
  if (!identity || !output) {
    ADD_FAILURE() << "no object";
    return false;
  }
  JS::Rooted<JS::Value> id(cx, JS::NumberValue(aUserContextId));
  JS::Rooted<JS::Value> inner(cx, JS::ObjectValue(*identity));
  if (!JS_SetProperty(cx, identity, "userContextId", id) || !JS_SetProperty(cx, output, "wrappedJSObject", inner)) {
    ADD_FAILURE() << "no property";
    return false;
  }
  nsCOMPtr<nsISupports> subject;
  if (NS_FAILED(nsContentUtils::XPConnect()->WrapJS(cx, output, NS_GET_IID(nsISupports), getter_AddRefs(subject)))) {
    ADD_FAILURE() << "the object cannot be wrapped";
    return false;
  }
  nsCOMPtr<nsIObserverService> service = services::GetObserverService();
  if (!service || NS_FAILED(service->NotifyObservers(subject, "contextual-identity-deleted", nullptr))) {
    ADD_FAILURE() << "the event cannot be emitted";
    return false;
  }
  return true;
}

nsCString SuffixOf(uint32_t aUserContextId) {
  OriginAttributes attributes;
  attributes.mUserContextId = aUserContextId;
  nsAutoCString suffix;
  attributes.CreateSuffix(suffix);
  return nsCString(suffix);
}

already_AddRefed<nsIChannel> NewDoHChannel() {
  nsCOMPtr<nsIURI> uri;
  if (NS_FAILED(NS_NewURI(getter_AddRefs(uri), "https://example.com/dns-query"_ns))) {
    return nullptr;
  }
  nsCOMPtr<nsIChannel> channel;
  if (NS_FAILED(NS_NewChannel(getter_AddRefs(channel), uri, nsContentUtils::GetSystemPrincipal(),
                              nsILoadInfo::SEC_ALLOW_CROSS_ORIGIN_SEC_CONTEXT_IS_NULL, nsIContentPolicy::TYPE_OTHER))) {
    return nullptr;
  }
  return channel.forget();
}

// A string pref set for the length of a test and given back to what it was.
class PrefGuard {
 public:
  PrefGuard(const char* aName, const nsCString& aValue) : mName(aName) {
    mHad = NS_SUCCEEDED(Preferences::GetCString(aName, mOld));
    EXPECT_EQ(Preferences::SetCString(aName, aValue), NS_OK);
  }
  ~PrefGuard() {
    if (mHad) {
      Preferences::SetCString(mName, mOld);
    } else {
      Preferences::ClearUser(mName);
    }
  }

 private:
  const char* mName;
  bool mHad = false;
  nsCString mOld;
};

// The channel of a DoH request as the proxy lookup of TRRServiceChannel sees it: what StealthTRRServiceOnProxyAnswer reads of it
// (its cancellation, its load info) and does to it (ends it).
struct FakeServiceChannel {
  bool mCanceled = false;
  int mAborted = 0;
  nsresult mAbortStatus = NS_OK;
  RefPtr<TRRLoadInfo> mLoadInfo = new TRRLoadInfo(nullptr, nsIContentPolicy::TYPE_OTHER);

  nsresult GetCanceled(bool* aCanceled) {
    *aCanceled = mCanceled;
    return NS_OK;
  }
  nsresult AsyncAbort(nsresult aStatus) {
    ++mAborted;
    mAbortStatus = aStatus;
    return NS_OK;
  }
  already_AddRefed<nsILoadInfo> LoadInfo() {
    nsCOMPtr<nsILoadInfo> loadInfo = mLoadInfo.get();
    return loadInfo.forget();
  }
  void InContainer(uint32_t aUserContextId) {
    OriginAttributes attributes;
    attributes.mUserContextId = aUserContextId;
    nsCOMPtr<nsILoadInfo> loadInfo = mLoadInfo.get();
    EXPECT_EQ(loadInfo->SetOriginAttributes(attributes), NS_OK);
  }
};

// A SOCKS5 proxy info, the answer of the proxy lookup that a DoH request of a container with a proxy gets.
already_AddRefed<nsIProxyInfo> NewSocksProxyInfo() {
  nsCOMPtr<nsIProtocolProxyService> pps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
  nsCOMPtr<nsIProxyInfo> info;
  if (!pps || NS_FAILED(pps->NewProxyInfoWithAuth("socks"_ns, "192.0.2.7"_ns, 1080, ""_ns, ""_ns, ""_ns, ""_ns, 0, UINT32_MAX, nullptr,
                                                  getter_AddRefs(info)))) {
    return nullptr;
  }
  return info.forget();
}

void InitHttp() {
  nsresult rv;
  nsCOMPtr<nsIProtocolHandler> http = do_GetService(NS_NETWORK_PROTOCOL_CONTRACTID_PREFIX "http", &rv);
  EXPECT_TRUE(NS_SUCCEEDED(rv) && http);
  // The TLS of a connection asked for off the main thread needs the security service.
  net_EnsurePSMInit();
}

// A listening socket on this host that accepts nothing: the connection of the browser to it completes (the system holds it in
// the backlog) and the CONNECT it writes is never answered, so the connection stays being made for as long as the test needs.
class SilentProxy {
 public:
  bool Start() {
    mListen = PR_OpenTCPSocket(PR_AF_INET);
    PRNetAddr addr;
    if (!mListen || PR_InitializeNetAddr(PR_IpAddrLoopback, 0, &addr) != PR_SUCCESS || PR_Bind(mListen, &addr) != PR_SUCCESS ||
        PR_Listen(mListen, 8) != PR_SUCCESS || PR_GetSockName(mListen, &addr) != PR_SUCCESS) {
      ADD_FAILURE() << "no socket to listen on";
      return false;
    }
    mPort = PR_ntohs(addr.inet.port);
    nsCOMPtr<nsIProtocolProxyService> pps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    if (!pps || NS_FAILED(pps->NewProxyInfoWithAuth("http"_ns, "127.0.0.1"_ns, mPort, ""_ns, ""_ns, ""_ns, ""_ns, 0, UINT32_MAX, nullptr,
                                                    getter_AddRefs(mKeep)))) {
      ADD_FAILURE() << "no proxy info";
      return false;
    }
    return true;
  }
  ~SilentProxy() {
    if (mListen) {
      PR_Close(mListen);
    }
  }
  nsProxyInfo* Info() const { return static_cast<nsProxyInfo*>(mKeep.get()); }

 private:
  PRFileDesc* mListen = nullptr;
  int32_t mPort = 0;
  nsCOMPtr<nsIProxyInfo> mKeep;
};

// How many connections, and attempts at one, the connection manager has for the host aHost in the container aUserContextId: idle
// and active connections and the sockets being made, read on the socket thread where the manager runs, with the manager's own
// GetConnectionData, and after everything that was dispatched to that thread before (the speculative connections the test asked
// for, and the closing the observer put there when the event was emitted).
uint32_t ConnectionsOf(const char* aHost, uint32_t aUserContextId) {
  nsCOMPtr<nsISocketTransportService> service = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID);
  nsCOMPtr<nsIEventTarget> sts = do_QueryInterface(service);
  EXPECT_TRUE(sts);
  if (!sts) {
    return 0;
  }
  const nsCString suffix = SuffixOf(aUserContextId);
  const nsCString host(aHost);
  Atomic<uint32_t> total{0};
  Atomic<bool> done{false};
  nsresult dispatched = sts->Dispatch(NS_NewRunnableFunction("TestStealthSessionClosed::Count", [&]() {
    nsTArray<HttpRetParams> entries;
    if (gHttpHandler && gHttpHandler->ConnMgr()) {
      gHttpHandler->ConnMgr()->GetConnectionData(&entries);
    }
    uint32_t sum = 0;
    for (const HttpRetParams& entry : entries) {
      if (entry.host.Equals(host) && entry.port == 443 && entry.originAttributesSuffix.Equals(suffix)) {
        sum += static_cast<uint32_t>(entry.active.Length() + entry.idle.Length() + entry.dnsAndSocks.Length());
      }
    }
    total = sum;
    done = true;
    NS_DispatchToMainThread(NS_NewRunnableFunction("TestStealthSessionClosed::Counted", [] {}));
  }), NS_DISPATCH_NORMAL);
  EXPECT_TRUE(NS_SUCCEEDED(dispatched));
  if (NS_FAILED(dispatched)) {
    return 0;
  }
  SpinEventLoopUntil("TestStealthSessionClosed: the socket thread counts the connections of the manager"_ns, [&]() -> bool { return done; });
  return total;
}

}  // namespace

// The DoH request of a lookup of a container that was removed does not start: StealthTRRApplyContext, the first thing TRR does
// with the channel of the request, ends it with the cancellation. The request of a container that stays, and the one of the
// default container, are left as they were.
// Red on the old code: nothing hears the event, so the request of the removed container starts (false, NS_OK).
TEST(TestStealthSessionClosed, TheDoHRequestOfAContainerThatWasRemovedDoesNotStartAndTheOneOfAContainerThatStaysDoes)
{
  ASSERT_TRUE(StartTheResolver());
  const uint32_t removed = 9101;
  const uint32_t stays = 9102;

  nsCOMPtr<nsIChannel> before = NewDoHChannel();
  ASSERT_TRUE(before);
  nsresult rv = NS_ERROR_FAILURE;
  EXPECT_FALSE(StealthTRRApplyContext(SuffixOf(removed), before, &rv)) << "the container is still there";
  EXPECT_EQ(rv, NS_OK);

  ASSERT_TRUE(ContainerRemoved(removed));

  nsCOMPtr<nsIChannel> ofRemoved = NewDoHChannel();
  nsCOMPtr<nsIChannel> ofStays = NewDoHChannel();
  nsCOMPtr<nsIChannel> ofDefault = NewDoHChannel();
  ASSERT_TRUE(ofRemoved && ofStays && ofDefault);
  rv = NS_OK;
  EXPECT_TRUE(StealthTRRApplyContext(SuffixOf(removed), ofRemoved, &rv)) << "the request of a removed container does not start";
  EXPECT_EQ(rv, NS_ERROR_ABORT);
  rv = NS_ERROR_FAILURE;
  EXPECT_FALSE(StealthTRRApplyContext(SuffixOf(stays), ofStays, &rv));
  EXPECT_EQ(rv, NS_OK);
  rv = NS_ERROR_FAILURE;
  EXPECT_FALSE(StealthTRRApplyContext(""_ns, ofDefault, &rv));
  EXPECT_EQ(rv, NS_OK);
}

// A lookup of a container that was removed is not tried again, whatever its failure says; the same failure of a container that
// stays is. The arguments are the ones nsHostResolver::MaybeRetryTRRLookup passes (nsHostResolver.cpp, the hook on its first
// line): the fields of the record of the lookup and the two statuses of the attempt. The lookup is the one of the case that was
// lost: an IPv4 lookup whose A request failed on the CONNECT of the proxy, on its first attempt.
// Red on the old code: the lookup of the removed container is retried (true).
TEST(TestStealthSessionClosed, TheLookupOfAContainerThatWasRemovedIsNotRetriedAndTheOneOfAContainerThatStaysIs)
{
  ASSERT_TRUE(StartTheResolver());
  const uint32_t removed = 9111;
  const uint32_t stays = 9112;
  PrefGuard roads("network.trr.stealth.roads", "9111=socks5,name,address,port80,v4,v6;9112=socks5,name,address,port80,v4,v6"_ns);

  mozilla::DataMutex<RefPtr<TRRQuery>> query("TestStealthSessionClosed.query");
  {
    RefPtr<TRRQuery> held = new TRRQuery(nullptr, nullptr);
    held->mTRRAFailReason = TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE;
    held->mTRRAAAAFailReason = TRRSkippedReason::TRR_NO_ANSWERS;
    auto lock = query.Lock();
    lock.ref() = held;
  }
  const nsCString noServer;
  auto retried = [&](uint32_t aUserContextId) {
    return StealthSessionRetryTRR(nsIRequest::TRR_ONLY_MODE, noServer, SuffixOf(aUserContextId), 1, PR_AF_INET, query, NS_ERROR_UNKNOWN_HOST,
                                  NS_OK);
  };

  EXPECT_TRUE(retried(removed)) << "the container is still there";
  EXPECT_TRUE(retried(stays));

  ASSERT_TRUE(ContainerRemoved(removed));

  EXPECT_FALSE(retried(removed)) << "a lookup of a removed container is not retried";
  EXPECT_TRUE(retried(stays)) << "the container that stays keeps its retry";
}

// The connections of a container that was removed end, and the ones of a container that stays are left. Each container has a
// speculative connection to a proxy that answers nothing (the entry of its connection info has an attempt at one, which the
// manager counts; the connection info is the DoH server's, whose speculative connection no lookup holds, as the one of a page's origin
// behind this proxy is held until the lookup of its origin ends); the event is emitted; the socket thread runs what the observer put on
// it, then the count of the test, which the test spins for; and the manager has nothing for the removed container and still has its
// connection for the other.
// Red on the old code: the connection of the removed container is still there (the count is 1).
TEST(TestStealthSessionClosed, TheConnectionsOfAContainerThatWasRemovedAreClosedAndTheOnesOfAContainerThatStaysAreNot)
{
  ASSERT_TRUE(StartTheResolver());
  InitHttp();
  ASSERT_TRUE(gHttpHandler);
  const uint32_t removed = 9121;
  const uint32_t stays = 9122;
  PrefGuard roads("network.trr.stealth.roads", "9121=http,name,address,port80,v4;9122=http,name,address,port80,v4"_ns);
  SilentProxy proxy;
  ASSERT_TRUE(proxy.Start());
  const char* host = "doh.closed-test";

  OriginAttributes ofRemoved;
  ofRemoved.mUserContextId = removed;
  OriginAttributes ofStays;
  ofStays.mUserContextId = stays;
  RefPtr<nsHttpConnectionInfo> removedInfo =
      new nsHttpConnectionInfo(nsDependentCString(host), 443, ""_ns, ""_ns, proxy.Info(), ofRemoved, true, false);
  RefPtr<nsHttpConnectionInfo> staysInfo =
      new nsHttpConnectionInfo(nsDependentCString(host), 443, ""_ns, ""_ns, proxy.Info(), ofStays, true, false);
  removedInfo = removedInfo->Mutate().SetIsTrrServiceChannel(true).Finalize();
  staysInfo = staysInfo->Mutate().SetIsTrrServiceChannel(true).Finalize();
  ASSERT_TRUE(NS_SUCCEEDED(gHttpHandler->SpeculativeConnect(removedInfo, nullptr, 0, nullptr)));
  ASSERT_TRUE(NS_SUCCEEDED(gHttpHandler->SpeculativeConnect(staysInfo, nullptr, 0, nullptr)));
  ASSERT_EQ(ConnectionsOf(host, removed), 1u) << "the manager has the attempt of the container that is going to be removed";
  ASSERT_EQ(ConnectionsOf(host, stays), 1u) << "the manager has the attempt of the container that stays";

  ASSERT_TRUE(ContainerRemoved(removed));

  EXPECT_EQ(ConnectionsOf(host, removed), 0u) << "the connections of a removed container are closed";
  EXPECT_EQ(ConnectionsOf(host, stays), 1u) << "the connection of the container that stays is left";
}

// The proxy answer of the DoH request of a container that was removed, when it comes after the event, ends the request with
// the cancellation and does not connect: TRRServiceChannel::OnProxyAvailable returns at once. The answer is a proxy (the answer
// that connects). The request of a container that stays connects, and a request that was cancelled is left to Mozilla's code.
// Red on the old code: the answer is a proxy, so the channel is not ended (false, no abort).
TEST(TestStealthSessionClosed, TheProxyAnswerOfARequestOfAContainerThatWasRemovedEndsItWithTheCancellationAndDoesNotConnect)
{
  ASSERT_TRUE(StartTheResolver());
  const uint32_t removed = 9131;
  const uint32_t stays = 9132;
  nsCOMPtr<nsIProxyInfo> proxy = NewSocksProxyInfo();
  ASSERT_TRUE(proxy);

  FakeServiceChannel ofRemoved;
  ofRemoved.InContainer(removed);
  FakeServiceChannel ofStays;
  ofStays.InContainer(stays);
  FakeServiceChannel cancelled;
  cancelled.InContainer(removed);
  cancelled.mCanceled = true;

  EXPECT_FALSE(StealthTRRServiceOnProxyAnswer(&ofRemoved, NS_OK, proxy)) << "the container is still there";
  EXPECT_EQ(ofRemoved.mAborted, 0);

  ASSERT_TRUE(ContainerRemoved(removed));

  EXPECT_TRUE(StealthTRRServiceOnProxyAnswer(&ofRemoved, NS_OK, proxy)) << "the answer of a removed container does not connect";
  EXPECT_EQ(ofRemoved.mAborted, 1);
  EXPECT_EQ(ofRemoved.mAbortStatus, NS_ERROR_ABORT);
  EXPECT_FALSE(StealthTRRServiceOnProxyAnswer(&ofStays, NS_OK, proxy));
  EXPECT_EQ(ofStays.mAborted, 0);
  EXPECT_FALSE(StealthTRRServiceOnProxyAnswer(&cancelled, NS_ERROR_FAILURE, nullptr));
  EXPECT_EQ(cancelled.mAborted, 0);
}
