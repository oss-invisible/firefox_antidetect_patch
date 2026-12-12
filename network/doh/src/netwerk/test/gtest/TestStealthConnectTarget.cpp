/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh)
//
// The tunnel (CONNECT) of an HTTP or HTTPS proxy goes to the address the browser resolved, and everything that names the origin stays
// the name (StealthConnectTarget.h). What is run here is the real request writer of HTTP/1.1 (nsHttpConnection::MakeConnectString,
// the function the hook of the CONNECT line sits in) on a connection info that carries the resolved literal, read back as the proxy
// reads it; the control of every case is the same call without the literal, where the line is the name, as in Firefox. The HTTP/2
// tunnel writes the same host from the same function (StealthConnectHostOf) and is checked by its source in
// juggler/tests/the_connect_of_a_proxied_tunnel_names_the_address_the_browser_resolved.test.mjs. The lookup runs on the real DNS
// service, with network.dns.forceResolve standing for the DoH answer.

#include <initializer_list>

#include "gtest/gtest.h"

#include "NullHttpTransaction.h"
#include "StealthConnectTarget.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "nsComponentManagerUtils.h"
#include "nsHttp.h"
#include "nsHttpConnection.h"
#include "nsHttpConnectionInfo.h"
#include "nsHttpHandler.h"
#include "nsHttpRequestHead.h"
#include "nsIDNSService.h"
#include "nsIProtocolHandler.h"
#include "nsIProtocolProxyService.h"
#include "nsIRequest.h"
#include "nsNetCID.h"
#include "nsNetUtil.h"
#include "nsProxyInfo.h"
#include "nsReadableUtils.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"
#include "nsTArray.h"

using namespace mozilla;
using namespace mozilla::net;

namespace {

// Holds what a test makes for as long as the test runs, so that the functions are given plain pointers.
struct Kit {
  nsTArray<RefPtr<nsProxyInfo>> mProxies;
  nsTArray<RefPtr<nsHttpConnectionInfo>> mConnections;

  nsProxyInfo* Proxy(const char* aType) {
    nsCOMPtr<nsIProtocolProxyService> ps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    if (!ps) {
      return nullptr;
    }
    nsCOMPtr<nsIProxyInfo> info;
    nsresult rv = ps->NewProxyInfoWithAuth(nsDependentCString(aType), "gw.test"_ns, 8080, ""_ns, ""_ns, ""_ns, ""_ns, 0,
                                           UINT32_MAX, nullptr, getter_AddRefs(info));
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

// The CONNECT request of the tunnel of aCi, as nsHttpConnection::MakeConnectString writes it for the proxy.
struct ConnectRequest {
  nsCString mLine;  // the request line, without the end of line
  nsCString mHost;  // the Host header of the CONNECT request
};

ConnectRequest ConnectOf(nsHttpConnectionInfo* aCi) {
  ConnectRequest request;
  // The HTTP handler is the one that gives the request its version and its user agent.
  nsresult rv;
  nsCOMPtr<nsIProtocolHandler> http = do_GetService(NS_NETWORK_PROTOCOL_CONTRACTID_PREFIX "http", &rv);
  EXPECT_TRUE(NS_SUCCEEDED(rv) && http);
  RefPtr<NullHttpTransaction> trans = new NullHttpTransaction(aCi, nullptr, 0, false);
  nsHttpRequestHead head;
  nsAutoCString text;
  rv = nsHttpConnection::MakeConnectString(trans, &head, text, false);
  EXPECT_TRUE(NS_SUCCEEDED(rv));
  int32_t end = text.Find("\r\n");
  EXPECT_NE(end, kNotFound);
  request.mLine = Substring(text, 0, end == kNotFound ? text.Length() : end);
  EXPECT_TRUE(NS_SUCCEEDED(head.GetHeader(nsHttp::Host, request.mHost)));
  return request;
}

nsIDNSService::DNSFlags Flags(std::initializer_list<nsIDNSService::DNSFlags> aFlags) {
  uint32_t all = 0;
  for (auto flag : aFlags) {
    all |= flag;
  }
  return static_cast<nsIDNSService::DNSFlags>(all);
}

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

// A stand-in for a transaction: what the list holds is an ARefBase, and what is asked of it is to be answered once.
class Waiter final : public ARefBase {
 public:
  NS_INLINE_DECL_THREADSAFE_REFCOUNTING(Waiter, override)
  int mResumed = 0;
  int mClosed = 0;
  nsresult mCloseError = NS_OK;
  nsresult mResumeResult = NS_OK;

 private:
  ~Waiter() = default;
};

// What the guard does with the answer of a lookup, with the stand-ins: the same function, the same two answers.
void FinishWith(nsHttpConnectionInfo* aCi, nsresult aStatus) {
  StealthConnectFinish(
      aCi, aStatus,
      [](ARefBase* aWaiter) {
        auto* waiter = static_cast<Waiter*>(aWaiter);
        ++waiter->mResumed;
        return waiter->mResumeResult;
      },
      [](ARefBase* aWaiter, nsresult aError) {
        auto* waiter = static_cast<Waiter*>(aWaiter);
        ++waiter->mClosed;
        waiter->mCloseError = aError;
      });
}

}  // namespace

TEST(StealthConnectTarget, OnlyANameThroughAnHttpOrHttpsProxyNeedsATarget)
{
  Kit k;
  // A tunnel to a name through an HTTP proxy and through an HTTPS proxy.
  EXPECT_TRUE(StealthConnectNeedsTarget(k.Conn(k.Proxy("http"), "origin.test")));
  EXPECT_TRUE(StealthConnectNeedsTarget(k.Conn(k.Proxy("https"), "origin.test")));
  // The controls. The plain-text request through an HTTP proxy is no CONNECT: it keeps the absolute URI, the proxy resolves.
  EXPECT_FALSE(StealthConnectNeedsTarget(k.Conn(k.Proxy("http"), "origin.test", false)));
  // SOCKS is sent the address by the socket transport already; no proxy at all connects to the host.
  EXPECT_FALSE(StealthConnectNeedsTarget(k.Conn(k.Proxy("socks"), "origin.test")));
  EXPECT_FALSE(StealthConnectNeedsTarget(k.Conn(nullptr, "origin.test")));
  // An origin that is an address has no name to resolve.
  EXPECT_FALSE(StealthConnectNeedsTarget(k.Conn(k.Proxy("http"), "198.51.100.4")));
  EXPECT_FALSE(StealthConnectNeedsTarget(k.Conn(k.Proxy("http"), "2001:db8::4")));
  // The wildcard connection info of an HTTP/2 proxy has no origin.
  EXPECT_FALSE(StealthConnectNeedsTarget(k.Conn(k.Proxy("https"), "*")));
  EXPECT_FALSE(StealthConnectNeedsTarget(nullptr));
}

TEST(StealthConnectTarget, ALiteralIsAnIPv4OrIPv6AddressWithoutBrackets)
{
  EXPECT_TRUE(StealthConnectIsLiteral("203.0.113.7"_ns));
  EXPECT_TRUE(StealthConnectIsLiteral("2001:db8::7"_ns));
  EXPECT_TRUE(StealthConnectIsLiteral("::1"_ns));
  EXPECT_FALSE(StealthConnectIsLiteral("origin.test"_ns));
  EXPECT_FALSE(StealthConnectIsLiteral("[2001:db8::7]"_ns));
  EXPECT_FALSE(StealthConnectIsLiteral(""_ns));
}

TEST(StealthConnectTarget, TheLookupAsksWhatTheConnectionAsksOfTheHostResolver)
{
  const auto kIgnoreSocks = nsIDNSService::RESOLVE_IGNORE_SOCKS_DNS;
  // The same flags DnsAndConnectSocket::SetupDnsFlags gives the lookup of a host of the same transaction.
  EXPECT_EQ(StealthConnectDnsFlags(0, false, false), kIgnoreSocks);
  EXPECT_EQ(StealthConnectDnsFlags(NS_HTTP_REFRESH_DNS, false, false), Flags({nsIDNSService::RESOLVE_BYPASS_CACHE, kIgnoreSocks}));
  EXPECT_EQ(StealthConnectDnsFlags(NS_HTTP_DISABLE_IPV4, false, false), Flags({nsIDNSService::RESOLVE_DISABLE_IPV4, kIgnoreSocks}));
  EXPECT_EQ(StealthConnectDnsFlags(NS_HTTP_DISABLE_IPV6, false, false), Flags({nsIDNSService::RESOLVE_DISABLE_IPV6, kIgnoreSocks}));
  EXPECT_EQ(StealthConnectDnsFlags(0, false, true), Flags({nsIDNSService::RESOLVE_DISABLE_IPV6, kIgnoreSocks}));
  // Never both families off.
  EXPECT_EQ(StealthConnectDnsFlags(NS_HTTP_DISABLE_IPV4 | NS_HTTP_DISABLE_IPV6, true, true),
            Flags({nsIDNSService::RESOLVE_DISABLE_IPV4, kIgnoreSocks}));
  // The TRR mode of the transaction travels in its two bits.
  EXPECT_EQ(StealthConnectDnsFlags(NS_HTTP_TRR_FLAGS_FROM_MODE(nsIRequest::TRR_ONLY_MODE), false, false),
            Flags({nsIDNSService::GetFlagsFromTRRMode(nsIRequest::TRR_ONLY_MODE), kIgnoreSocks}));
}

// The control and the case in one: with no literal the CONNECT names the origin, as in Firefox; with the literal it names the
// address, and everything else of the connection info is still the name.
TEST(StealthConnectTarget, TheConnectNamesTheLiteralTheNameStaysEverywhereElse)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");

  ConnectRequest before = ConnectOf(ci);
  EXPECT_TRUE(StringBeginsWith(before.mLine, "CONNECT origin.test:443 HTTP/"_ns)) << before.mLine.get();
  EXPECT_STREQ(before.mHost.get(), "origin.test:443");

  StealthConnectSettle(ci, "203.0.113.7"_ns);
  ConnectRequest after = ConnectOf(ci);
  EXPECT_TRUE(StringBeginsWith(after.mLine, "CONNECT 203.0.113.7:443 HTTP/"_ns)) << after.mLine.get();
  EXPECT_STREQ(after.mHost.get(), "203.0.113.7:443");

  // The name is still where the SNI, the certificate check and the Host of the request inside the tunnel read it.
  EXPECT_STREQ(ci->Origin(), "origin.test");
  EXPECT_STREQ(ci->GetOrigin().get(), "origin.test");
  EXPECT_EQ(ci->OriginPort(), 443);
}

TEST(StealthConnectTarget, AnIPv6LiteralIsBracketedInTheConnect)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("https"), "origin.test");
  EXPECT_TRUE(StringBeginsWith(ConnectOf(ci).mLine, "CONNECT origin.test:443 HTTP/"_ns));

  StealthConnectSettle(ci, "2001:db8::7"_ns);
  ConnectRequest request = ConnectOf(ci);
  EXPECT_TRUE(StringBeginsWith(request.mLine, "CONNECT [2001:db8::7]:443 HTTP/"_ns)) << request.mLine.get();
  EXPECT_STREQ(request.mHost.get(), "[2001:db8::7]:443");
  EXPECT_STREQ(ci->Origin(), "origin.test");
}

TEST(StealthConnectTarget, TheHostOfAConnectIsTheOriginUnlessALiteralIsSettled)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");
  const char* origin = ci->Origin();

  EXPECT_EQ(StealthConnectHostOf(ci, origin), origin) << "not asked yet";
  EXPECT_EQ(StealthConnectHostOf(nullptr, origin), origin);

  StealthConnectSettle(ci, ""_ns);
  EXPECT_EQ(StealthConnectHostOf(ci, origin), origin) << "settled with nothing: the CONNECT names the origin";

  StealthConnectSettle(ci, "203.0.113.7"_ns);
  EXPECT_STREQ(StealthConnectHostOf(ci, origin), "203.0.113.7");
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kDone);

  // A literal that was not settled (a lookup that ended in an error) is not used.
  nsHttpConnectionInfo* failed = k.Conn(k.Proxy("http"), "other.test");
  failed->StealthConnectLiteralOf().mHost = "203.0.113.8"_ns;
  EXPECT_EQ(StealthConnectHostOf(failed, failed->Origin()), failed->Origin());
}

// The lookup, on the real DNS service. network.dns.forceResolve stands for the answer of DoH: every name resolves to it.
TEST(StealthConnectTarget, TheLookupSettlesTheAddressOfTheName)
{
  PrefGuard force("network.dns.forceResolve", "203.0.113.7"_ns);
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");

  bool done = false;
  nsresult status = NS_ERROR_FAILURE;
  ASSERT_EQ(StealthConnectResolve(ci, 0, [&](nsresult aStatus) {
              status = aStatus;
              done = true;
            }),
            NS_OK);
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kResolving);
  ASSERT_TRUE(SpinEventLoopUntil("StealthConnectTarget"_ns, [&] { return done; }));

  EXPECT_EQ(status, NS_OK);
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kDone);
  EXPECT_STREQ(ci->StealthConnectLiteralOf().mHost.get(), "203.0.113.7");
  EXPECT_TRUE(StringBeginsWith(ConnectOf(ci).mLine, "CONNECT 203.0.113.7:443 HTTP/"_ns));
  EXPECT_STREQ(ci->Origin(), "origin.test");
}

// A name that does not resolve ends the lookup with the error and leaves nothing settled, so the transaction fails the way a
// connection to a name that does not resolve fails, and never goes on with the name.
TEST(StealthConnectTarget, ANameThatDoesNotResolveSettlesNothing)
{
  Kit k;
  // ".onion" is refused by the DNS service itself (network.dns.blockDotOnion), with no network and no answer to wait for.
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "hidden.onion");
  bool done = false;
  nsresult status = NS_OK;
  nsresult started = StealthConnectResolve(ci, 0, [&](nsresult aStatus) {
    status = aStatus;
    done = true;
  });
  if (NS_SUCCEEDED(started)) {
    ASSERT_TRUE(SpinEventLoopUntil("StealthConnectTarget"_ns, [&] { return done; }));
    EXPECT_TRUE(NS_FAILED(status));
  }
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kNone);
  EXPECT_TRUE(ci->StealthConnectLiteralOf().mHost.IsEmpty());
  EXPECT_TRUE(StringBeginsWith(ConnectOf(ci).mLine, "CONNECT hidden.onion:443 HTTP/"_ns));
}

// The DoH server is not resolved by DoH: its CONNECT goes to network.trr.bootstrapAddr when the service has one for it.
TEST(StealthConnectTarget, TheDohServerGoesToTheBootstrapAddress)
{
  EXPECT_STREQ(StealthConnectTrrLiteral(true, "203.0.113.9"_ns).get(), "203.0.113.9");
  EXPECT_STREQ(StealthConnectTrrLiteral(true, "2001:db8::9"_ns).get(), "2001:db8::9");
  // No bootstrap address for this server, or a value that is no address: the CONNECT names the server, as before.
  EXPECT_TRUE(StealthConnectTrrLiteral(false, "203.0.113.9"_ns).IsEmpty());
  EXPECT_TRUE(StealthConnectTrrLiteral(true, ""_ns).IsEmpty());
  EXPECT_TRUE(StealthConnectTrrLiteral(true, "doh-alt.test"_ns).IsEmpty());

  Kit k;
  nsHttpConnectionInfo* plain = k.Conn(k.Proxy("https"), "doh.test");
  RefPtr<nsHttpConnectionInfo> trr = plain->Mutate().SetIsTrrServiceChannel(true).Finalize();
  ASSERT_TRUE(trr->GetIsTrrServiceChannel());
  EXPECT_TRUE(StealthConnectNeedsTarget(trr));
  EXPECT_TRUE(StringBeginsWith(ConnectOf(trr).mLine, "CONNECT doh.test:443 HTTP/"_ns)) << "control: nothing settled";

  StealthConnectSettle(trr, StealthConnectTrrLiteral(true, "203.0.113.9"_ns));
  ConnectRequest request = ConnectOf(trr);
  EXPECT_TRUE(StringBeginsWith(request.mLine, "CONNECT 203.0.113.9:443 HTTP/"_ns)) << request.mLine.get();
  EXPECT_STREQ(trr->Origin(), "doh.test");

  // A connection made by the service settles by itself and is not refused: it has no lookup behind it.
  RefPtr<nsHttpConnectionInfo> speculative = plain->Mutate().SetIsTrrServiceChannel(true).Finalize();
  bool resumed = false;
  EXPECT_FALSE(StealthConnectHoldSpeculation(speculative, 0, [&](nsresult) { resumed = true; }, [&](nsresult aStatus) { FinishWith(speculative, aStatus); }));
  EXPECT_FALSE(resumed);
  EXPECT_EQ(speculative->StealthConnectLiteralOf().mState, StealthConnectState::kDone);
}

// A speculative connection to a name behind an HTTP or HTTPS proxy takes the way of a transaction: it waits for the lookup of the
// origin, and is made again (the guard calls DoSpeculativeConnection) once the literal is in the connection info.
TEST(StealthConnectTarget, ASpeculativeTunnelToANameIsHeldForTheLookupAndRepeated)
{
  PrefGuard force("network.dns.forceResolve", "203.0.113.7"_ns);
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("https"), "origin.test");
  int resumed = 0;
  nsresult status = NS_ERROR_FAILURE;
  auto onEnd = [ci](nsresult aStatus) { FinishWith(ci, aStatus); };
  auto resume = [&](nsresult aStatus) {
    ++resumed;
    status = aStatus;
  };
  EXPECT_TRUE(StealthConnectHoldSpeculation(ci, 0, resume, onEnd));
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kResolving);
  EXPECT_EQ(resumed, 0) << "nothing is repeated before the lookup is over";
  // A second speculative connection of the same connection info waits for the same lookup.
  EXPECT_TRUE(StealthConnectHoldSpeculation(ci, 0, resume, onEnd));
  ASSERT_TRUE(SpinEventLoopUntil("StealthConnectTarget"_ns, [&] { return resumed == 2; }));
  EXPECT_EQ(status, NS_OK);
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kDone);
  EXPECT_TRUE(ci->StealthConnectLiteralOf().mSpeculative.IsEmpty());
  // The repeated connection finds its literal and goes on at once; its CONNECT names the address and the name stays the origin.
  EXPECT_FALSE(StealthConnectHoldSpeculation(ci, 0, resume, onEnd));
  EXPECT_EQ(resumed, 2);
  EXPECT_TRUE(StringBeginsWith(ConnectOf(ci).mLine, "CONNECT 203.0.113.7:443 HTTP/"_ns));
  EXPECT_STREQ(ci->Origin(), "origin.test");
}

// A lookup that fails answers the speculative connection with the error (the guard lets it drop) and settles nothing.
TEST(StealthConnectTarget, ASpeculativeTunnelWhoseLookupFailsIsAnsweredWithTheError)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "hidden.onion");
  int resumed = 0;
  nsresult status = NS_OK;
  EXPECT_TRUE(StealthConnectHoldSpeculation(
      ci, 0,
      [&](nsresult aStatus) {
        ++resumed;
        status = aStatus;
      },
      [ci](nsresult aStatus) { FinishWith(ci, aStatus); }));
  if (resumed == 0) {
    ASSERT_TRUE(SpinEventLoopUntil("StealthConnectTarget"_ns, [&] { return resumed == 1; }));
  }
  EXPECT_EQ(resumed, 1);
  EXPECT_TRUE(NS_FAILED(status));
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kNone);
  EXPECT_TRUE(ci->StealthConnectLiteralOf().mSpeculative.IsEmpty());
}

// The controls: what needs no literal goes on at once, as before, and nothing is held or looked up.
TEST(StealthConnectTarget, ASpeculativeConnectionThatNeedsNoLiteralGoesOnAtOnce)
{
  Kit k;
  auto never = [](nsresult) { FAIL() << "nothing is held"; };
  auto none = [](nsresult) {};
  for (nsHttpConnectionInfo* ci : {k.Conn(k.Proxy("http"), "origin.test", false), k.Conn(k.Proxy("socks"), "origin.test"),
                                    k.Conn(nullptr, "origin.test"), k.Conn(k.Proxy("http"), "198.51.100.4")}) {
    EXPECT_FALSE(StealthConnectHoldSpeculation(ci, 0, never, none));
    EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kNone);
    EXPECT_TRUE(ci->StealthConnectLiteralOf().mSpeculative.IsEmpty());
  }
  nsHttpConnectionInfo* settled = k.Conn(k.Proxy("http"), "origin.test");
  StealthConnectSettle(settled, "203.0.113.7"_ns);
  EXPECT_FALSE(StealthConnectHoldSpeculation(settled, 0, never, none));
}

// The authority of the two CONNECT writers of a session (HTTP/1.1 and the HTTP/2 tunnel): RFC 3986 on the address we put (an IPv6 address
// between brackets) and in the HTTP/1.1 line, which is the real writer (it brackets the origin literal of the URL, https://[2001:db8::1]/);
// in the HTTP/2 tunnel the origin we do not replace is Mozilla's string, joined to ":" and the port. IPv4 and names as they are.
// (A connection info of an HTTP/2 tunnel cannot be made here without a session: both lines are rebuilt from the same function.)
nsCString H2Authority(nsHttpConnectionInfo* aCi) {
  nsCString authority = StealthConnectAuthorityOf(aCi, aCi->GetOrigin());
  authority.Append(':');
  authority.AppendInt(aCi->OriginPort());
  return authority;
}

TEST(StealthConnectTarget, TheAuthorityOfEveryTunnelIsRfc3986ExceptTheHttp2OneOfAnUnreplacedOrigin)
{
  Kit k;
  struct Case {
    const char* mOrigin;
    const char* mSettled;  // the literal the lookup gave, or null
    const char* mAuthority;    // the HTTP/2 authority
    const char* mLineAuthority;  // the one of the HTTP/1.1 line
  };
  const Case cases[] = {
      {"origin.test", "2001:db8::7", "[2001:db8::7]:443", "[2001:db8::7]:443"},  // a name resolved to IPv6
      {"2001:db8::1", nullptr, "2001:db8::1:443", "[2001:db8::1]:443"},          // https://[2001:db8::1]/: Mozilla's string in h2
      {"origin.test", "203.0.113.7", "203.0.113.7:443", "203.0.113.7:443"},      // a name resolved to IPv4
      {"198.51.100.4", nullptr, "198.51.100.4:443", "198.51.100.4:443"},         // an IPv4 origin
      {"origin.test", nullptr, "origin.test:443", "origin.test:443"},            // nothing settled: the name, as Mozilla writes it
  };
  for (const Case& c : cases) {
    nsHttpConnectionInfo* ci = k.Conn(k.Proxy("https"), c.mOrigin);
    if (c.mSettled) {
      StealthConnectSettle(ci, nsDependentCString(c.mSettled));
    }
    EXPECT_STREQ(H2Authority(ci).get(), c.mAuthority) << c.mOrigin;
    nsCString line = ConnectOf(ci).mLine;
    nsCString expected = "CONNECT "_ns + nsDependentCString(c.mLineAuthority) + " HTTP/"_ns;
    EXPECT_TRUE(StringBeginsWith(line, expected)) << c.mOrigin << ": " << line.get();
    EXPECT_STREQ(ci->Origin(), c.mOrigin) << "the origin stays what it is";
  }
}

// The HTTP/2 authority of an origin we do not replace is Mozilla's string, even when a proxy refuses it (as the retail does): the brackets are only on the address we replace.
TEST(StealthConnectTarget, TheHttp2AuthorityOfAnOriginWeDoNotReplaceIsMozillasString)
{
  Kit k;
  // (a) an IPv6 origin, nothing replaced: Mozilla's expression, GetOrigin() + ":" + OriginPort(); the HTTP/1.1 line is Mozilla's, brackets included.
  nsHttpConnectionInfo* literal = k.Conn(k.Proxy("https"), "2001:db8::1");
  nsCString mozilla(literal->GetOrigin());
  mozilla.Append(':');
  mozilla.AppendInt(literal->OriginPort());
  EXPECT_STREQ(mozilla.get(), "2001:db8::1:443") << "Mozilla's expression";
  EXPECT_STREQ(H2Authority(literal).get(), mozilla.get());
  nsCString line = ConnectOf(literal).mLine;
  EXPECT_TRUE(StringBeginsWith(line, "CONNECT [2001:db8::1]:443 HTTP/"_ns)) << line.get();
  // (b) a name replaced by an IPv6 address: the address we put is written as an authority.
  nsHttpConnectionInfo* replaced = k.Conn(k.Proxy("https"), "origin.test");
  StealthConnectSettle(replaced, "2001:db8::7"_ns);
  EXPECT_STREQ(H2Authority(replaced).get(), "[2001:db8::7]:443");
  // (c) an IPv4 origin, nothing replaced.
  EXPECT_STREQ(H2Authority(k.Conn(k.Proxy("https"), "198.51.100.4")).get(), "198.51.100.4:443");
}

// The authority of the address we put is not written here: it is what NS_GenerateHostPort writes for the same text, the function
// Mozilla writes every host of a request with and the HTTP/1.1 CONNECT line calls on it (nsHttpConnection::MakeConnectString). So for
// any text, brackets, zone, a text that is already bracketed and the error of a zone that starts the host included, the HTTP/2
// authority is Mozilla's own, and where the function succeeds the HTTP/2 ":authority" and the HTTP/1.1 line name the same host and port.
// (An error leaves the function's output as it wrote it up to there, and the HTTP/1.1 line is written from it the same way.)
TEST(StealthConnectTarget, TheAuthorityOfTheAddressWePutIsWhatNSGenerateHostPortWritesForTheSameHost)
{
  struct Case {
    const char* mHost;
    const char* mAuthority;  // what NS_GenerateHostPort writes for it without a port, for the reader of this test
  };
  const Case cases[] = {
      {"203.0.113.7", "203.0.113.7"},         // IPv4
      {"origin.test", "origin.test"},         // a name
      {"2001:db8::7", "[2001:db8::7]"},       // IPv6, no zone
      {"fe80::1%eth0", "[fe80::1]"},          // IPv6 with a zone: the zone is dropped
      {"[2001:db8::7]", "[[2001:db8::7]]"},   // a text that starts with "[": it holds a ':' and is bracketed again
      {"%eth0::1", "["},                      // "%" at position 0: the function fails after writing "["
  };
  Kit k;
  for (const Case& c : cases) {
    nsHttpConnectionInfo* ci = k.Conn(k.Proxy("https"), "origin.test");
    StealthConnectSettle(ci, nsDependentCString(c.mHost));
    nsCString mozilla;
    const nsresult rv = NS_GenerateHostPort(nsDependentCString(c.mHost), -1, mozilla);
    EXPECT_STREQ(mozilla.get(), c.mAuthority) << c.mHost;
    EXPECT_STREQ(StealthConnectAuthorityOf(ci, ci->GetOrigin()).get(), mozilla.get()) << c.mHost;
    if (NS_FAILED(rv)) {
      continue;
    }
    nsCString withPort;
    EXPECT_EQ(NS_GenerateHostPort(nsDependentCString(c.mHost), ci->OriginPort(), withPort), NS_OK);
    EXPECT_STREQ(H2Authority(ci).get(), withPort.get()) << c.mHost;
    nsCString line = ConnectOf(ci).mLine;
    nsCString expected = "CONNECT "_ns + withPort + " HTTP/"_ns;
    EXPECT_TRUE(StringBeginsWith(line, expected)) << c.mHost << ": " << line.get();
  }
}

// Two transactions meet the same connection info while its lookup runs: the first starts it, the second only waits. Both are given
// the answer, each once. (The first code resumed the transaction that started the lookup and nothing else: the second waited for ever.)
TEST(StealthConnectTarget, EveryTransactionWaitingForTheLookupIsResumedOnce)
{
  PrefGuard force("network.dns.forceResolve", "203.0.113.7"_ns);
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");
  RefPtr<Waiter> first = new Waiter();
  RefPtr<Waiter> second = new Waiter();

  EXPECT_EQ(StealthConnectHold(ci->StealthConnectLiteralOf(), first), 1u);
  bool done = false;
  nsresult status = NS_ERROR_FAILURE;
  ASSERT_EQ(StealthConnectResolve(ci, 0, [&](nsresult aStatus) {
              status = aStatus;
              FinishWith(ci, aStatus);
              done = true;
            }),
            NS_OK);
  // The second one arrives while the lookup is on its way.
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kResolving);
  EXPECT_EQ(StealthConnectHold(ci->StealthConnectLiteralOf(), second), 2u);
  ASSERT_TRUE(SpinEventLoopUntil("StealthConnectTarget"_ns, [&] { return done; }));

  EXPECT_EQ(status, NS_OK);
  EXPECT_EQ(first->mResumed, 1);
  EXPECT_EQ(second->mResumed, 1);
  EXPECT_EQ(first->mClosed, 0);
  EXPECT_EQ(second->mClosed, 0);
  EXPECT_TRUE(ci->StealthConnectLiteralOf().mWaiters.IsEmpty());
  // A second end of the same lookup answers nobody again.
  FinishWith(ci, NS_OK);
  EXPECT_EQ(first->mResumed, 1);
  EXPECT_EQ(second->mResumed, 1);
}

TEST(StealthConnectTarget, ALookupThatFailsClosesEveryWaitingTransactionOnceWithItsError)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "hidden.onion");
  RefPtr<Waiter> first = new Waiter();
  RefPtr<Waiter> second = new Waiter();
  StealthConnectHold(ci->StealthConnectLiteralOf(), first);
  StealthConnectHold(ci->StealthConnectLiteralOf(), second);

  bool done = false;
  nsresult started = StealthConnectResolve(ci, 0, [&](nsresult aStatus) {
    FinishWith(ci, aStatus);
    done = true;
  });
  if (NS_FAILED(started)) {
    // The service refused the name at once, as the guard sees it: the answer is the error of the call.
    FinishWith(ci, started);
  } else {
    ASSERT_TRUE(SpinEventLoopUntil("StealthConnectTarget"_ns, [&] { return done; }));
  }

  for (Waiter* waiter : {first.get(), second.get()}) {
    EXPECT_EQ(waiter->mResumed, 0);
    EXPECT_EQ(waiter->mClosed, 1);
    EXPECT_TRUE(NS_FAILED(waiter->mCloseError));
  }
  EXPECT_EQ(ci->StealthConnectLiteralOf().mState, StealthConnectState::kNone);
  EXPECT_TRUE(ci->StealthConnectLiteralOf().mWaiters.IsEmpty());
}

// The manager closes a transaction it cannot dispatch; the others are not touched by it.
TEST(StealthConnectTarget, ATransactionTheManagerRefusesIsClosedAndTheOthersAreNot)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");
  RefPtr<Waiter> good = new Waiter();
  RefPtr<Waiter> refused = new Waiter();
  refused->mResumeResult = NS_ERROR_NOT_AVAILABLE;
  StealthConnectHold(ci->StealthConnectLiteralOf(), refused);
  StealthConnectHold(ci->StealthConnectLiteralOf(), good);
  FinishWith(ci, NS_OK);
  EXPECT_EQ(good->mResumed, 1);
  EXPECT_EQ(good->mClosed, 0);
  EXPECT_EQ(refused->mResumed, 1);
  EXPECT_EQ(refused->mClosed, 1);
  EXPECT_EQ(refused->mCloseError, NS_ERROR_NOT_AVAILABLE);
}

// A transaction that is told to leave HTTP/2 replaces its connection info by a clone (nsHttpTransaction::DisableSpdy), after the
// guard: the clone keeps the literal, so its CONNECT still names the address.
TEST(StealthConnectTarget, ACloneKeepsTheLiteralOfAFinishedLookupOnly)
{
  Kit k;
  nsHttpConnectionInfo* ci = k.Conn(k.Proxy("http"), "origin.test");
  StealthConnectSettle(ci, "203.0.113.7"_ns);
  RefPtr<nsHttpConnectionInfo> clone = ci->Mutate().SetNoSpdy(true).Finalize();
  EXPECT_EQ(clone->StealthConnectLiteralOf().mState, StealthConnectState::kDone);
  EXPECT_STREQ(clone->StealthConnectLiteralOf().mHost.get(), "203.0.113.7");
  EXPECT_TRUE(StringBeginsWith(ConnectOf(clone).mLine, "CONNECT 203.0.113.7:443 HTTP/"_ns));

  // Controls: nothing asked yet, and a lookup still running, are not carried (the waiters stay with the original).
  nsHttpConnectionInfo* fresh = k.Conn(k.Proxy("http"), "other.test");
  RefPtr<nsHttpConnectionInfo> freshClone = fresh->Mutate().SetNoSpdy(true).Finalize();
  EXPECT_EQ(freshClone->StealthConnectLiteralOf().mState, StealthConnectState::kNone);
  fresh->StealthConnectLiteralOf().mState = StealthConnectState::kResolving;
  RefPtr<nsHttpConnectionInfo> runningClone = fresh->Mutate().SetNoSpdy(true).Finalize();
  EXPECT_EQ(runningClone->StealthConnectLiteralOf().mState, StealthConnectState::kNone);
}
