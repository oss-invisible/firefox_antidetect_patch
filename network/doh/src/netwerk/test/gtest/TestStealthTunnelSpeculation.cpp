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
// which forceResolve leaves alone.
Exchange SpeculateThroughALoopbackProxy(const nsACString& aAuthorization, const nsCString& aAnswer) {
  Exchange out;
  InitHttp();
  PrefGuard force("network.dns.forceResolve", "203.0.113.7"_ns);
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
