/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh)
//
// The speculative connection through an HTTP or HTTPS proxy that CONNECTs and handshakes with the site (StealthTunnelSpeculation.h).
// What is run here is the real code: the transaction, the function the guard calls to make it (StealthTunnelSpeculationFor), the
// function the two hooks of DnsAndConnectSocket::SetupConn call (StealthTunnelDrivesConnect), the real writer of the CONNECT
// (nsHttpConnection::MakeConnectString, which reads the request head of the transaction), and its WriteSegments with a connection
// and a socket that are stand-ins, the answers of a proxy as bytes. The last cases run the whole path against a proxy that is a
// socket on this host: a speculative connection to a name through an HTTP proxy writes the CONNECT, and the ClientHello of the site
// follows the 200 on the same socket; a proxy that refuses is left in silence. Each case has its control: Mozilla's own transactions
// (the plain speculative one, the null one) give Mozilla's values, and the CONNECT of the transaction has no Proxy-Authorization, as the
// CONNECT of Mozilla's own transactions has none.

#include <algorithm>
#include <cstring>
#include <initializer_list>

#include "gtest/gtest.h"

#include "HttpConnectionBase.h"
#include "NullHttpTransaction.h"
#include "SpeculativeTransaction.h"
#include "StealthConnectTarget.h"
#include "StealthTunnelSpeculation.h"
#include "mozilla/Components.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "nsAHttpConnection.h"
#include "nsAHttpTransaction.h"
#include "nsCOMPtr.h"
#include "nsHttp.h"
#include "nsHttpConnection.h"
#include "nsHttpConnectionInfo.h"
#include "nsHttpHandler.h"
#include "nsHttpRequestHead.h"
#include "nsHttpResponseHead.h"
#include "nsIDNSService.h"
#include "nsIProtocolHandler.h"
#include "nsIProtocolProxyService.h"
#include "nsIProxyInfo.h"
#include "nsNetCID.h"
#include "nsProxyInfo.h"
#include "nsQueryObject.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"
#include "nsTArray.h"
#include "prerror.h"
#include "prinrval.h"
#include "prio.h"
#include "prnetdb.h"

using namespace mozilla;
using namespace mozilla::net;

namespace {

// The HTTP handler is the one that gives a request its version, its user agent and the table of header names.
void InitHttp() {
  nsresult rv;
  nsCOMPtr<nsIProtocolHandler> http = do_GetService(NS_NETWORK_PROTOCOL_CONTRACTID_PREFIX "http", &rv);
  EXPECT_TRUE(NS_SUCCEEDED(rv) && http);
}

// Holds what a test makes for as long as the test runs, so that the functions are given plain pointers.
struct Kit {
  nsTArray<RefPtr<nsProxyInfo>> mProxies;
  nsTArray<RefPtr<nsHttpConnectionInfo>> mConnections;

  nsProxyInfo* Proxy(const char* aType, const char* aHost = "gw.test", int32_t aPort = 8080, const nsACString& aAuthorization = ""_ns,
                     uint32_t aFlags = 0) {
    nsCOMPtr<nsIProtocolProxyService> ps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    if (!ps) {
      return nullptr;
    }
    nsCOMPtr<nsIProxyInfo> info;
    nsresult rv = ps->NewProxyInfoWithAuth(nsDependentCString(aType), nsDependentCString(aHost), aPort, ""_ns, ""_ns, aAuthorization,
                                           ""_ns, aFlags, UINT32_MAX, nullptr, getter_AddRefs(info));
    if (NS_FAILED(rv) || !info) {
      return nullptr;
    }
    mProxies.AppendElement(static_cast<nsProxyInfo*>(info.get()));
    return mProxies.LastElement();
  }

  // A MASQUE (HTTP/3) proxy, the type only NewMASQUEProxyInfo makes.
  nsProxyInfo* Masque() {
    nsCOMPtr<nsIProtocolProxyService> ps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    if (!ps) {
      return nullptr;
    }
    nsCOMPtr<nsIProxyInfo> info;
    nsresult rv = ps->NewMASQUEProxyInfo("gw.test"_ns, 8443, "https://gw.test:8443/.well-known/masque/udp/{target_host}/{target_port}/"_ns,
                                         ""_ns, ""_ns, 0, UINT32_MAX, nullptr, getter_AddRefs(info));
    if (NS_FAILED(rv) || !info) {
      return nullptr;
    }
    mProxies.AppendElement(static_cast<nsProxyInfo*>(info.get()));
    return mProxies.LastElement();
  }

  // aTls: https:// (a tunnel through an HTTP or HTTPS proxy); false: http:// (the absolute URI, no tunnel).
  nsHttpConnectionInfo* Conn(nsProxyInfo* aProxy, const char* aOrigin, bool aTls = true) {
    mConnections.AppendElement(new nsHttpConnectionInfo(nsDependentCString(aOrigin), aTls ? 443 : 80, ""_ns, ""_ns, aProxy,
                                                        OriginAttributes(), aTls, false));
    return mConnections.LastElement();
  }
};

// A pref set for the length of a test and given back to what it was.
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

// The CONNECT request of the tunnel of a transaction, as nsHttpConnection::MakeConnectString writes it for the proxy: the function that
// reads the request head of the transaction and the one the hook of the literal sits in.
nsCString ConnectTextOf(nsAHttpTransaction* aTrans) {
  nsHttpRequestHead head;
  nsAutoCString text;
  nsresult rv = nsHttpConnection::MakeConnectString(aTrans, &head, text, false);
  EXPECT_TRUE(NS_SUCCEEDED(rv));
  return nsCString(text);
}

bool Has(const nsCString& aText, const char* aPart) { return aText.Find(aPart) != kNotFound; }

// A connection that takes what the transaction gives it and says what a connection says to the head of a CONNECT answer: it asks for a
// reset on the 200 (nsHttpConnection::HandleTunnelResponse) and leaves everything else to the transaction.
class FakeConnection final : public nsAHttpConnection {
 public:
  NS_INLINE_DECL_REFCOUNTING_INHERITED(FakeConnection, nsAHttpConnection)
  NS_DECL_NSAHTTPCONNECTION(mNothing)

  // What it was given.
  uint32_t mHeadsGiven = 0;
  uint16_t mStatusGiven = 0;
  uint32_t mDontReuseCalls = 0;
  nsCString mPushedBack;
  // What it answers.
  bool mResetOn200 = true;
  RefPtr<nsAHttpConnection> mNothing;  // the connection the forwarding methods of the macro would forward to: none

 private:
  ~FakeConnection() = default;
};

nsresult FakeConnection::OnHeadersAvailable(nsAHttpTransaction*, nsHttpRequestHead*, nsHttpResponseHead* aHead, bool* aReset) {
  ++mHeadsGiven;
  mStatusGiven = aHead->Status();
  *aReset = mResetOn200 && mStatusGiven == 200;
  return NS_OK;
}
void FakeConnection::CloseTransaction(nsAHttpTransaction*, nsresult) {}
nsresult FakeConnection::TakeTransport(nsISocketTransport**, nsIAsyncInputStream**, nsIAsyncOutputStream**) {
  return NS_ERROR_NOT_IMPLEMENTED;
}
WebTransportSessionBase* FakeConnection::GetWebTransportSession(nsAHttpTransaction*) { return nullptr; }
bool FakeConnection::IsPersistent() { return true; }
bool FakeConnection::IsReused() { return false; }
void FakeConnection::DontReuse() { ++mDontReuseCalls; }
nsresult FakeConnection::PushBack(const char* aData, uint32_t aLength) {
  mPushedBack.Assign(aData, aLength);
  return NS_OK;
}
already_AddRefed<HttpConnectionBase> FakeConnection::TakeHttpConnection() { return nullptr; }
already_AddRefed<HttpConnectionBase> FakeConnection::HttpConnection() { return nullptr; }
void FakeConnection::CurrentBrowserIdChanged(uint64_t) {}
PRIntervalTime FakeConnection::LastWriteTime() { return 0; }

// The socket: what the proxy sent, one read at a time, and what it says when there is nothing more (the connection keeps that condition).
class FakeWriter final : public nsAHttpSegmentWriter {
 public:
  nsresult OnWriteSegment(char* aSegment, uint32_t aCount, uint32_t* aWritten) override {
    ++mCalls;
    if (mNext >= mReads.Length()) {
      *aWritten = 0;
      return mWhenEmpty;
    }
    const nsCString& read = mReads[mNext++];
    uint32_t n = std::min<uint32_t>(aCount, read.Length());
    memcpy(aSegment, read.get(), n);
    *aWritten = n;
    return NS_OK;
  }

  nsTArray<nsCString> mReads;
  size_t mNext = 0;
  uint32_t mCalls = 0;
  nsresult mWhenEmpty = NS_BASE_STREAM_WOULD_BLOCK;
};

struct Written {
  nsresult mRv;
  uint32_t mCount;
};

Written WriteOnce(nsAHttpTransaction* aTrans, FakeWriter& aWriter) {
  uint32_t count = 99;
  nsresult rv = aTrans->WriteSegments(&aWriter, 4096, &count);
  return {rv, count};
}

const char kAnswer200[] = "HTTP/1.1 200 Connection established\r\n\r\n";

nsCString Answer(uint32_t aStatus, const char* aReason) {
  nsCString head;
  head.AppendPrintf("HTTP/1.1 %u %s\r\nProxy-Authenticate: Basic realm=\"x\"\r\nContent-Length: 0\r\n\r\n", aStatus, aReason);
  return head;
}

// A proxy that is a socket on this host: it accepts the connection the browser opens, reads the CONNECT, and answers what the test says.
// The bound only turns a connection that never comes (or a request that is never written) into a failure: a green run never waits for it.
const PRIntervalTime kBound = PR_SecondsToInterval(30);
const int32_t kTimedOut = -2;

class LoopbackProxy {
 public:
  ~LoopbackProxy() {
    if (mClient) {
      PR_Close(mClient);
    }
    if (mListen) {
      PR_Close(mListen);
    }
  }

  bool Listen() {
    mListen = PR_OpenTCPSocket(PR_AF_INET);
    PRNetAddr addr;
    if (!mListen || PR_InitializeNetAddr(PR_IpAddrLoopback, 0, &addr) != PR_SUCCESS || PR_Bind(mListen, &addr) != PR_SUCCESS ||
        PR_Listen(mListen, 1) != PR_SUCCESS || PR_GetSockName(mListen, &addr) != PR_SUCCESS) {
      return false;
    }
    mPort = PR_ntohs(addr.inet.port);
    return true;
  }
  int32_t Port() const { return mPort; }

  bool Accept() {
    PRNetAddr peer;
    mClient = PR_Accept(mListen, &peer, kBound);
    return mClient != nullptr;
  }

  // The request line and the headers, up to the empty line.
  nsCString ReadRequest() {
    nsCString text;
    char buffer[1024];
    while (text.Find("\r\n\r\n") == kNotFound) {
      int32_t n = Recv(buffer, sizeof(buffer));
      if (n <= 0) {
        break;
      }
      text.Append(buffer, n);
    }
    return text;
  }

  // 0 or less than 0: the other side closed (or kTimedOut: it did not).
  int32_t Recv(char* aBuffer, size_t aSize) {
    int32_t n = PR_Recv(mClient, aBuffer, aSize, 0, kBound);
    if (n < 0 && PR_GetError() == PR_IO_TIMEOUT_ERROR) {
      return kTimedOut;
    }
    return n;
  }

  void Send(const nsCString& aText) { EXPECT_EQ(PR_Send(mClient, aText.get(), aText.Length(), 0, kBound), (int32_t)aText.Length()); }

 private:
  PRFileDesc* mListen = nullptr;
  PRFileDesc* mClient = nullptr;
  int32_t mPort = 0;
};

struct Exchange {
  nsCString mRequest;
  int32_t mAfter = -1;  // how many bytes the browser wrote after the answer (kTimedOut: it waited, and neither wrote nor closed)
  unsigned char mFirstBytes[6] = {};
};

// A speculative connection to origin.test through an HTTP proxy that is a socket here, with the proxy answering aAnswer to the CONNECT. The
// name resolves to 203.0.113.7 (network.dns.forceResolve stands for the DoH answer), which the CONNECT names. The proxy is at 127.0.0.1,
// which forceResolve leaves alone. Context 0 has an HTTP road that takes addresses (network.trr.stealth.roads): with no road the connection is
// the direct line, and Mozilla's CONNECT names the origin.
Exchange SpeculateThroughALoopbackProxy(const nsACString& aAuthorization, const nsCString& aAnswer) {
  Exchange out;
  InitHttp();
  PrefGuard force("network.dns.forceResolve", "203.0.113.7"_ns);
  PrefGuard roads("network.trr.stealth.roads", "0=http,name,address,port80,v4"_ns);
  // The browser has the DNS service, created on the main thread before any speculative connection. Off the main thread
  // nsDNSService::GetSingleton does not create it and gives null (nsDNSService2.cpp:823-825), and the lookup of the origin
  // (StealthConnectLookup::Start, StealthConnectTarget.cpp) asks for it on the socket thread, as Mozilla does in
  // DnsAndConnectSocket.cpp: here nothing has created it yet, so it is created first, as the browser does.
  nsCOMPtr<nsIDNSService> dns = mozilla::components::DNS::Service();
  if (!dns) {
    ADD_FAILURE() << "the DNS service was not created on the main thread";
    return out;
  }
  LoopbackProxy proxy;
  if (!proxy.Listen()) {
    ADD_FAILURE() << "no socket to listen on";
    return out;
  }
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http", "127.0.0.1", proxy.Port(), aAuthorization), "origin.test");
  EXPECT_TRUE(ci);
  if (!ci || !gHttpHandler) {
    return out;
  }
  // The call of the preconnect of a page (StealthSpeculativeThroughProxy): the manager of the handler, with the connection info of the
  // request that follows.
  EXPECT_TRUE(NS_SUCCEEDED(gHttpHandler->MaybeSpeculativeConnectWithHTTPSRR(ci, nullptr, 0, false)));
  if (!proxy.Accept()) {
    ADD_FAILURE() << "the browser opened no connection to the proxy";
    return out;
  }
  out.mRequest = proxy.ReadRequest();
  proxy.Send(aAnswer);
  out.mAfter = proxy.Recv(reinterpret_cast<char*>(out.mFirstBytes), sizeof(out.mFirstBytes));
  return out;
}

}  // namespace

// The head of the answer: the status line and the headers up to the empty line, in whatever pieces the socket gives it, and what comes
// after the head is not taken.
TEST(StealthTunnelSpeculation, TheHeadReaderTakesTheHeadOfTheAnswerAndNothingAfterIt)
{
  InitHttp();
  const nsCString head = "HTTP/1.1 200 Connection established\r\nProxy-Agent: test\r\n\r\n"_ns;
  const nsCString after = "\x16\x03\x01"_ns;

  StealthTunnelHeadReader whole(4096);
  uint32_t consumed = 0;
  nsCString all = head + after;
  EXPECT_TRUE(NS_SUCCEEDED(whole.Feed(all.get(), all.Length(), &consumed)));
  EXPECT_TRUE(whole.Done());
  EXPECT_EQ(consumed, head.Length()) << "the three bytes of what follows are not the head's";
  ASSERT_TRUE(whole.Head());
  EXPECT_EQ(whole.Head()->Status(), 200);

  StealthTunnelHeadReader pieces(4096);
  for (uint32_t i = 0; i < head.Length(); ++i) {
    EXPECT_FALSE(pieces.Done());
    EXPECT_TRUE(NS_SUCCEEDED(pieces.Feed(head.get() + i, 1, &consumed)));
    EXPECT_EQ(consumed, 1u);
  }
  EXPECT_TRUE(pieces.Done()) << "a head in pieces of one byte is the head";
  EXPECT_EQ(pieces.Head()->Status(), 200);

  // The empty line is not the end while it is not there; an interim answer is dropped and the final one is read; a bare LF ends a line.
  StealthTunnelHeadReader open(4096);
  const nsCString notYet = "HTTP/1.1 200 OK\r\nX: y\r\n"_ns;
  EXPECT_TRUE(NS_SUCCEEDED(open.Feed(notYet.get(), notYet.Length(), &consumed)));
  EXPECT_FALSE(open.Done());
  StealthTunnelHeadReader interim(4096);
  const nsCString two = "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 407 Proxy Authentication Required\r\n\r\n"_ns;
  EXPECT_TRUE(NS_SUCCEEDED(interim.Feed(two.get(), two.Length(), &consumed)));
  EXPECT_TRUE(interim.Done());
  EXPECT_EQ(interim.Head()->Status(), 407);
  StealthTunnelHeadReader lf(4096);
  const nsCString bare = "HTTP/1.0 200 OK\n\n"_ns;
  EXPECT_TRUE(NS_SUCCEEDED(lf.Feed(bare.get(), bare.Length(), &consumed)));
  EXPECT_TRUE(lf.Done());
  EXPECT_EQ(consumed, bare.Length());
}

// Control: what is no HTTP head is no answer, and ParseStatusLine alone would read it as a 0.9 answer with status 200.
TEST(StealthTunnelSpeculation, WhatIsNotAnHttpHeadIsRefusedAndALongHeadIsToo)
{
  InitHttp();
  uint32_t consumed = 0;
  for (const char* junk : {"garbage\r\n\r\n", "\r\n", "SSH-2.0-OpenSSH\r\n\r\n", "<html>200</html>\r\n\r\n"}) {
    StealthTunnelHeadReader reader(4096);
    EXPECT_TRUE(NS_FAILED(reader.Feed(junk, strlen(junk), &consumed))) << junk;
    EXPECT_FALSE(reader.Done()) << junk;
  }
  StealthTunnelHeadReader tooLong(16);
  const nsCString longHead = "HTTP/1.1 200 Connection established\r\n\r\n"_ns;
  EXPECT_EQ(tooLong.Feed(longHead.get(), longHead.Length(), &consumed), NS_ERROR_FILE_TOO_BIG);
  // A reader that is reset reads the next answer.
  StealthTunnelHeadReader again(4096);
  EXPECT_TRUE(NS_SUCCEEDED(again.Feed(longHead.get(), longHead.Length(), &consumed)));
  EXPECT_TRUE(again.Done());
  again.Reset();
  EXPECT_FALSE(again.Done());
  EXPECT_TRUE(NS_SUCCEEDED(again.Feed(longHead.get(), longHead.Length(), &consumed)));
  EXPECT_TRUE(again.Done());
}

// The hook of DnsAndConnectSocket::SetupConn: true for the transaction of the tunnel; Mozilla's value for the plain speculative
// transaction, for the null one and for none.
TEST(StealthTunnelSpeculation, TheHookSaysATunnelSpeculationDrivesTheConnectAndGivesMozillasValueForEveryOtherTransaction)
{
  InitHttp();
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");
  RefPtr<StealthTunnelSpeculation> ours = new StealthTunnelSpeculation(ci, nullptr, 0);
  RefPtr<SpeculativeTransaction> plain = new SpeculativeTransaction(ci, nullptr, 0, nullptr, false);
  RefPtr<NullHttpTransaction> null = new NullHttpTransaction(ci, nullptr, 0, false);
  for (bool mozilla : {false, true}) {
    EXPECT_TRUE(StealthTunnelDrivesConnect(ours.get(), mozilla)) << "Mozilla says " << mozilla;
    for (nsAHttpTransaction* other : std::initializer_list<nsAHttpTransaction*>{plain.get(), null.get(), nullptr}) {
      EXPECT_EQ(StealthTunnelDrivesConnect(other, mozilla), mozilla) << "Mozilla says " << mozilla;
    }
  }

  // The argument of the hook is Mozilla's expression of the branch of the idle connections, `FirstHopSSL() && !UsingConnect()`. For a
  // tunnel to a plain-text origin behind an HTTP proxy FirstHopSSL is false, so Mozilla's value is false and nothing but the hook can say
  // that the transaction drives the CONNECT; for every transaction of Mozilla it stays false. The proxy carries the nsIProxyInfo flag
  // ALWAYS_TUNNEL_VIA_PROXY, as the browser gives it to every http/https proxy of the session (juggler/SessionRoute.js, tunnelFlagFor);
  // necko turns it into the resolve flag RESOLVE_ALWAYS_TUNNEL (nsProtocolProxyService.cpp, NewProxyInfo_Internal), which makes
  // UsingConnect() true (nsHttpConnectionInfo.cpp).
  nsProxyInfo* alwaysTunnel = k.Proxy("http", "gw.test", 8080, ""_ns, nsIProxyInfo::ALWAYS_TUNNEL_VIA_PROXY);
  nsHttpConnectionInfo* plainTunnel = k.Conn(alwaysTunnel, "origin.test", false);
  ASSERT_TRUE(plainTunnel->UsingConnect());
  ASSERT_FALSE(plainTunnel->FirstHopSSL());
  const bool mozillaDrivesPlainTunnel = plainTunnel->FirstHopSSL() && !plainTunnel->UsingConnect();
  EXPECT_FALSE(mozillaDrivesPlainTunnel);
  RefPtr<StealthTunnelSpeculation> oursPlain = new StealthTunnelSpeculation(plainTunnel, nullptr, 0);
  RefPtr<SpeculativeTransaction> plainPlain = new SpeculativeTransaction(plainTunnel, nullptr, 0, nullptr, false);
  RefPtr<NullHttpTransaction> nullPlain = new NullHttpTransaction(plainTunnel, nullptr, 0, false);
  EXPECT_TRUE(StealthTunnelDrivesConnect(oursPlain.get(), mozillaDrivesPlainTunnel));
  for (nsAHttpTransaction* other : std::initializer_list<nsAHttpTransaction*>{plainPlain.get(), nullPlain.get(), nullptr}) {
    EXPECT_FALSE(StealthTunnelDrivesConnect(other, mozillaDrivesPlainTunnel));
  }
  // And for a tunnel to an https origin FirstHopSSL is true and UsingConnect is true: Mozilla's value is false there too.
  nsHttpConnectionInfo* tlsTunnel = k.Conn(k.Proxy("http"), "origin.test");
  ASSERT_TRUE(tlsTunnel->UsingConnect());
  ASSERT_TRUE(tlsTunnel->FirstHopSSL());
  EXPECT_FALSE(tlsTunnel->FirstHopSSL() && !tlsTunnel->UsingConnect());
  RefPtr<StealthTunnelSpeculation> oursTls = new StealthTunnelSpeculation(tlsTunnel, nullptr, 0);
  EXPECT_TRUE(StealthTunnelDrivesConnect(oursTls.get(), false));
}

// The guard makes the transaction only for the tunnel of an HTTP or HTTPS proxy, once, and gives it what the speculative one had.
TEST(StealthTunnelSpeculation, TheGuardMakesTheTransactionOnlyForTheTunnelOfAnHttpOrHttpsProxy)
{
  InitHttp();
  Kit k;
  auto made = [](nsHttpConnectionInfo* aCi) {
    RefPtr<SpeculativeTransaction> trans = new SpeculativeTransaction(aCi, nullptr, 0, nullptr, false);
    RefPtr<SpeculativeTransaction> got = StealthTunnelSpeculationFor(trans.get());
    return got;
  };
  auto isOurs = [](SpeculativeTransaction* aTrans) {
    RefPtr<StealthTunnelSpeculation> ours = do_QueryObject(aTrans);
    return !!ours;
  };
  for (const char* type : {"http", "https"}) {
    RefPtr<SpeculativeTransaction> got = made(k.Conn(k.Proxy(type), "origin.test"));
    ASSERT_TRUE(got) << type;
    EXPECT_TRUE(isOurs(got)) << type;
    // The tunnel is the request of an https origin; a plain-text one through an HTTP proxy is the absolute URI, no tunnel.
    EXPECT_FALSE(made(k.Conn(k.Proxy(type), "origin.test", false))) << type;
  }
  // An HTTP proxy that carries the nsIProxyInfo flag ALWAYS_TUNNEL_VIA_PROXY (necko turns it into the resolve flag RESOLVE_ALWAYS_TUNNEL)
  // tunnels whatever the scheme of the origin: it is one.
  nsProxyInfo* alwaysTunnel = k.Proxy("http", "gw.test", 8080, ""_ns, nsIProxyInfo::ALWAYS_TUNNEL_VIA_PROXY);
  EXPECT_TRUE(made(k.Conn(alwaysTunnel, "origin.test", false)));
  // No proxy, SOCKS, a MASQUE proxy, and the origin with a plain-text request: Mozilla's transaction stays.
  EXPECT_FALSE(made(k.Conn(nullptr, "origin.test")));
  EXPECT_FALSE(made(k.Conn(k.Proxy("socks"), "origin.test")));
  EXPECT_FALSE(made(k.Conn(k.Proxy("socks4"), "origin.test")));
  EXPECT_FALSE(made(k.Conn(k.Proxy("socks"), "origin.test", false)));
  EXPECT_FALSE(made(k.Conn(k.Proxy("http"), "origin.test", false)));
  nsProxyInfo* masque = k.Masque();
  ASSERT_TRUE(masque);
  EXPECT_FALSE(made(k.Conn(masque, "origin.test")));

  // Once: what the guard is given again is the transaction it made, and the transaction of a fallback is not made over.
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("https"), "origin.test");
  RefPtr<SpeculativeTransaction> first = made(ci);
  ASSERT_TRUE(first);
  RefPtr<SpeculativeTransaction> madeOverFirst = StealthTunnelSpeculationFor(first.get());
  EXPECT_FALSE(madeOverFirst);
  RefPtr<FallbackTransaction> fallback = new FallbackTransaction(ci, nullptr, 0, nullptr);
  RefPtr<SpeculativeTransaction> madeOverFallback = StealthTunnelSpeculationFor(fallback.get());
  EXPECT_FALSE(madeOverFallback);

  // It stands for the transaction it replaces: the connection info, the caps, and the limits that came with it.
  RefPtr<SpeculativeTransaction> source =
      new SpeculativeTransaction(ci, nullptr, NS_HTTP_LOAD_ANONYMOUS | NS_HTTP_ERROR_SOFTLY, nullptr, false);
  RefPtr<SpeculativeTransaction> bare = StealthTunnelSpeculationFor(source.get());
  ASSERT_TRUE(bare);
  EXPECT_EQ(bare->ConnectionInfo(), ci);
  EXPECT_EQ(bare->Caps(), source->Caps());
  EXPECT_TRUE(bare->ParallelSpeculativeConnectLimit().isNothing());
  EXPECT_TRUE(bare->IgnoreIdle().isNothing());
  EXPECT_TRUE(bare->Allow1918().isNothing());
  source->SetParallelSpeculativeConnectLimit(3);
  source->SetIgnoreIdle(true);
  source->SetAllow1918(true);
  RefPtr<SpeculativeTransaction> full = StealthTunnelSpeculationFor(source.get());
  ASSERT_TRUE(full);
  EXPECT_EQ(full->Caps(), source->Caps());
  EXPECT_EQ(full->ParallelSpeculativeConnectLimit().valueOr(0), 3u);
  EXPECT_EQ(full->IgnoreIdle().valueOr(false), true);
  EXPECT_EQ(full->Allow1918().valueOr(false), true);
}

// The CONNECT of the transaction is what the CONNECT of a speculative transaction of Mozilla is for the same connection info: no
// Proxy-Authorization, with an nsProxyInfo that has one and with one that has none (the control: Mozilla's plain speculative transaction and
// null transaction), and the request head is the same.
TEST(StealthTunnelSpeculation, TheConnectCarriesNoProxyAuthorizationWhateverTheProxyInfoHasAndIsThatOfMozillasTransaction)
{
  InitHttp();
  Kit k;
  for (const char* type : {"http", "https"}) {
    for (bool hasAuth : {true, false}) {
      nsProxyInfo* proxy = hasAuth ? k.Proxy(type, "gw.test", 8080, "Basic dTpw"_ns) : k.Proxy(type);
      nsHttpConnectionInfo* ci = k.Conn(proxy, "origin.test");
      ASSERT_TRUE(ci->ProxyAuthorizationHeader().IsEmpty() != hasAuth) << "the connection info holds the header of its proxy: " << type;
      RefPtr<StealthTunnelSpeculation> ours = new StealthTunnelSpeculation(ci, nullptr, 0);
      RefPtr<SpeculativeTransaction> plain = new SpeculativeTransaction(ci, nullptr, 0, nullptr, false);
      RefPtr<NullHttpTransaction> null = new NullHttpTransaction(ci, nullptr, 0, false);

      nsAutoCString value;
      ASSERT_TRUE(ours->RequestHead());
      EXPECT_TRUE(NS_FAILED(ours->RequestHead()->GetHeader(nsHttp::Proxy_Authorization, value))) << type << " auth " << hasAuth;
      EXPECT_FALSE(Has(ConnectTextOf(ours.get()), "Proxy-Authorization")) << type << " auth " << hasAuth;

      // The same CONNECT as the transaction of Mozilla for the same connection info, byte for byte.
      EXPECT_EQ(ConnectTextOf(ours.get()), ConnectTextOf(plain.get())) << type << " auth " << hasAuth;
      EXPECT_EQ(ConnectTextOf(ours.get()), ConnectTextOf(null.get())) << type << " auth " << hasAuth;
      nsAutoCString oursHead, plainHead;
      ours->RequestHead()->Flatten(oursHead, false);
      plain->RequestHead()->Flatten(plainHead, false);
      EXPECT_EQ(oursHead, plainHead) << type << " auth " << hasAuth;
    }
  }
}

// The 200: the head goes to the connection (which asks for the reset of HandleTunnelResponse), what followed it goes back to the
// connection, and the transaction is a null one from then on: it reads nothing and closes.
TEST(StealthTunnelSpeculation, TheAnswer200IsGivenToTheConnectionAndTheTransactionIsANullOneAfter)
{
  InitHttp();
  Kit k;
  RefPtr<StealthTunnelSpeculation> trans = new StealthTunnelSpeculation(k.Conn(k.Proxy("http"), "origin.test"), nullptr, 0);
  RefPtr<FakeConnection> conn = new FakeConnection();
  trans->SetConnection(conn);
  FakeWriter writer;
  writer.mReads.AppendElement(nsCString(kAnswer200) + "\x16\x03"_ns);

  Written first = WriteOnce(trans.get(), writer);
  EXPECT_EQ(first.mRv, NS_OK);
  EXPECT_EQ(first.mCount, 0u);
  EXPECT_EQ(conn->mHeadsGiven, 1u);
  EXPECT_EQ(conn->mStatusGiven, 200);
  EXPECT_EQ(conn->mPushedBack, "\x16\x03"_ns) << "the two bytes after the head are the connection's";
  EXPECT_EQ(conn->mDontReuseCalls, 0u);
  EXPECT_EQ(trans->Phase(), StealthTunnelPhase::kUp);

  uint32_t callsBefore = writer.mCalls;
  Written second = WriteOnce(trans.get(), writer);
  EXPECT_EQ(second.mRv, NS_BASE_STREAM_CLOSED) << "a null transaction takes nothing";
  EXPECT_EQ(second.mCount, 0u);
  EXPECT_EQ(writer.mCalls, callsBefore) << "and does not read the socket";
  EXPECT_EQ(conn->mHeadsGiven, 1u);
}

// The head in two reads, and no data yet: nothing is given to the connection before the head is whole, the transaction waits.
TEST(StealthTunnelSpeculation, AHeadInTwoReadsIsGivenOnceItIsWholeAndNoDataIsWaitedFor)
{
  InitHttp();
  Kit k;
  RefPtr<StealthTunnelSpeculation> trans = new StealthTunnelSpeculation(k.Conn(k.Proxy("https"), "origin.test"), nullptr, 0);
  RefPtr<FakeConnection> conn = new FakeConnection();
  trans->SetConnection(conn);
  FakeWriter writer;

  // Nothing to read: the socket would block (the connection keeps the condition and arms the next read), or it is closed (the
  // connection reads the condition and closes the transaction): the transaction returns neither and waits.
  EXPECT_EQ(WriteOnce(trans.get(), writer).mRv, NS_OK);
  writer.mWhenEmpty = NS_BASE_STREAM_CLOSED;
  EXPECT_EQ(WriteOnce(trans.get(), writer).mRv, NS_OK);
  EXPECT_EQ(conn->mHeadsGiven, 0u);
  EXPECT_EQ(trans->Phase(), StealthTunnelPhase::kAwaitingHead);

  nsCString answer(kAnswer200);
  writer.mReads.AppendElement(Substring(answer, 0, 12));
  writer.mReads.AppendElement(Substring(answer, 12));
  EXPECT_EQ(WriteOnce(trans.get(), writer).mRv, NS_OK);
  EXPECT_EQ(conn->mHeadsGiven, 0u) << "half a status line is no head";
  EXPECT_EQ(trans->Phase(), StealthTunnelPhase::kAwaitingHead);
  EXPECT_EQ(WriteOnce(trans.get(), writer).mRv, NS_OK);
  EXPECT_EQ(conn->mHeadsGiven, 1u);
  EXPECT_EQ(trans->Phase(), StealthTunnelPhase::kUp);
}

// An answer that is not 200 (the proxy asks for credentials, or fails): the connection is given the head, as for any transaction (its
// HandleTunnelResponse marks the CONNECT failed), and the transaction ends with the error Mozilla gives a CONNECT that did not
// succeed, the connection is not used again, and the transaction is closed from then on.
TEST(StealthTunnelSpeculation, AnAnswerOtherThan200ClosesTheTransactionWithTheErrorOfTheStatus)
{
  InitHttp();
  Kit k;
  struct Case {
    uint32_t mStatus;
    const char* mReason;
  };
  for (const Case& c : {Case{407, "Proxy Authentication Required"}, Case{502, "Bad Gateway"}, Case{403, "Forbidden"}}) {
    RefPtr<StealthTunnelSpeculation> trans = new StealthTunnelSpeculation(k.Conn(k.Proxy("http"), "origin.test"), nullptr, 0);
    RefPtr<FakeConnection> conn = new FakeConnection();
    trans->SetConnection(conn);
    FakeWriter writer;
    writer.mReads.AppendElement(Answer(c.mStatus, c.mReason));

    Written written = WriteOnce(trans.get(), writer);
    EXPECT_TRUE(NS_FAILED(written.mRv)) << c.mStatus;
    EXPECT_EQ(written.mRv, HttpProxyResponseToErrorCode(c.mStatus)) << c.mStatus;
    EXPECT_EQ(conn->mHeadsGiven, 1u) << c.mStatus;
    EXPECT_EQ(conn->mStatusGiven, c.mStatus);
    EXPECT_EQ(conn->mDontReuseCalls, 1u) << c.mStatus;
    EXPECT_EQ(trans->Phase(), StealthTunnelPhase::kRefused) << c.mStatus;
    EXPECT_EQ(WriteOnce(trans.get(), writer).mRv, NS_BASE_STREAM_CLOSED) << c.mStatus;
  }
}

// What is no answer at all ends the transaction too, and the connection is never asked about it.
TEST(StealthTunnelSpeculation, ABytesStreamThatIsNoHttpAnswerClosesTheTransactionAndTheConnectionIsNotUsedAgain)
{
  InitHttp();
  Kit k;
  RefPtr<StealthTunnelSpeculation> trans = new StealthTunnelSpeculation(k.Conn(k.Proxy("http"), "origin.test"), nullptr, 0);
  RefPtr<FakeConnection> conn = new FakeConnection();
  trans->SetConnection(conn);
  FakeWriter writer;
  writer.mReads.AppendElement("SSH-2.0-OpenSSH_9.0\r\n\r\n"_ns);
  EXPECT_TRUE(NS_FAILED(WriteOnce(trans.get(), writer).mRv));
  EXPECT_EQ(conn->mHeadsGiven, 0u);
  EXPECT_EQ(conn->mDontReuseCalls, 1u);
  EXPECT_EQ(trans->Phase(), StealthTunnelPhase::kRefused);
}

// Control: the transaction of Mozilla never read the answer, which is why the tunnel was never made: the same bytes, nothing read,
// nothing given to the connection, the transaction closed.
TEST(StealthTunnelSpeculation, TheSpeculativeTransactionOfMozillaReadsNoAnswer)
{
  InitHttp();
  Kit k;
  RefPtr<SpeculativeTransaction> plain = new SpeculativeTransaction(k.Conn(k.Proxy("http"), "origin.test"), nullptr, 0, nullptr, false);
  RefPtr<FakeConnection> conn = new FakeConnection();
  plain->SetConnection(conn);
  FakeWriter writer;
  writer.mReads.AppendElement(nsCString(kAnswer200));
  Written written = WriteOnce(plain.get(), writer);
  EXPECT_EQ(written.mRv, NS_BASE_STREAM_CLOSED);
  EXPECT_EQ(writer.mCalls, 0u);
  EXPECT_EQ(conn->mHeadsGiven, 0u);
}

// The whole path, with a proxy that is a socket: the speculative connection to a name through an HTTP proxy writes the CONNECT of the
// address the name resolved to, and the ClientHello of the site follows the 200 on the same socket. Without the transaction of the tunnel
// the browser writes nothing after it opens the connection: the proxy waits for a request that never comes.
TEST(StealthTunnelSpeculation, ASpeculativeConnectionThroughAnHttpProxyWritesTheConnectAndTheClientHelloFollowsThe200)
{
  Exchange seen = SpeculateThroughALoopbackProxy(""_ns, nsCString(kAnswer200));
  EXPECT_TRUE(StringBeginsWith(seen.mRequest, "CONNECT 203.0.113.7:443 HTTP/1.1\r\n"_ns)) << seen.mRequest.get();
  EXPECT_FALSE(Has(seen.mRequest, "Proxy-Authorization")) << seen.mRequest.get();
  ASSERT_EQ(seen.mAfter, 6) << "the first bytes the browser wrote after the 200";
  EXPECT_EQ(seen.mFirstBytes[0], 0x16) << "a TLS handshake record";
  EXPECT_EQ(seen.mFirstBytes[1], 0x03);
  EXPECT_EQ(seen.mFirstBytes[5], 0x01) << "a ClientHello";
}

// A proxy that asks for credentials: the nsProxyInfo of the session holds them, the CONNECT of the speculative connection carries none (it is
// the CONNECT of Mozilla's own transactions), the proxy answers 407, and the site is sent nothing: the connection closes with no byte after
// the answer, the ClientHello never goes out.
TEST(StealthTunnelSpeculation, AProxyThatAsksForCredentialsAnswers407AndTheSiteIsSentNothingWhateverTheProxyInfoHolds)
{
  Exchange seen = SpeculateThroughALoopbackProxy("Basic dTpw"_ns, Answer(407, "Proxy Authentication Required"));
  EXPECT_TRUE(StringBeginsWith(seen.mRequest, "CONNECT 203.0.113.7:443 HTTP/1.1\r\n"_ns)) << seen.mRequest.get();
  EXPECT_FALSE(Has(seen.mRequest, "Proxy-Authorization")) << seen.mRequest.get();
  EXPECT_NE(seen.mAfter, kTimedOut) << "the connection was not closed";
  EXPECT_LE(seen.mAfter, 0) << "nothing was written after the 407: no ClientHello";
}

// A proxy that refuses: the browser writes nothing more and closes the connection, in silence (the speculative connection fails as one does).
TEST(StealthTunnelSpeculation, AProxyThatRefusesTheTunnelIsLeftInSilence)
{
  Exchange seen = SpeculateThroughALoopbackProxy(""_ns, Answer(407, "Proxy Authentication Required"));
  EXPECT_TRUE(StringBeginsWith(seen.mRequest, "CONNECT 203.0.113.7:443 HTTP/1.1\r\n"_ns)) << seen.mRequest.get();
  EXPECT_NE(seen.mAfter, kTimedOut) << "the connection was not closed";
  EXPECT_LE(seen.mAfter, 0) << "nothing was written after the refusal";
}
