/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// Whether the exit of a context has IPv6 is one fact: the launch's for a
// context that goes out of this machine, the proxy's for a context that has one.
// The tables are those of the pure functions (the lists as strings, the fact of
// the launch as a bool) and of the pref reader around them. The suite is
// StealthDeclaredNetwork, which the candidate's gtest filter runs.

#include "../../base/StealthExitFamily.h"
#include "../../base/StealthIPv6Literal.h"
#include "HttpConnectionBase.h"
#include "gtest/gtest.h"
#include "StealthSessionResolver.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/net/DNS.h"
#include "nsHttpConnectionInfo.h"
#include "nsIProtocolProxyService.h"
#include "nsNetCID.h"
#include "nsProxyInfo.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"

using namespace mozilla::net;
using mozilla::Preferences;

namespace {

constexpr const char* kWithProxy = "network.trr.stealth.contexts";
constexpr const char* kWithoutIPv6 =
    "network.trr.stealth.contexts-without-ipv6";

// The two lists as they were, put back at the end of a test.
struct ContextLists {
  nsAutoCString mWithProxy;
  nsAutoCString mWithoutIPv6;
  bool mHadWithProxy;
  bool mHadWithoutIPv6;
  ContextLists()
      : mHadWithProxy(NS_SUCCEEDED(Preferences::GetCString(kWithProxy, mWithProxy))),
        mHadWithoutIPv6(
            NS_SUCCEEDED(Preferences::GetCString(kWithoutIPv6, mWithoutIPv6))) {}
  ~ContextLists() {
    Put(kWithProxy, mHadWithProxy, mWithProxy);
    Put(kWithoutIPv6, mHadWithoutIPv6, mWithoutIPv6);
  }
  static void Put(const char* aName, bool aHad, const nsACString& aValue) {
    if (aHad) {
      Preferences::SetCString(aName, aValue);
    } else {
      Preferences::ClearUser(aName);
    }
  }
};

struct Row {
  uint32_t mContext;
  const char* mWithProxy;
  const char* mWithoutIPv6;
  bool mLaunchHasIPv6;
  bool mExpected;
};

// A context with no proxy of its own takes the launch; a proxied one takes its
// own list and the launch does not matter.
const Row kRows[] = {
    // Nothing declared in the lists: the launch decides, for every context.
    {0, "", "", true, true},
    {0, "", "", false, false},
    {7, "", "", true, true},
    {7, "", "", false, false},
    // The list of the contexts without IPv6 says nothing for a context that
    // has no proxy: it is on no list of proxies, so the launch decides.
    {7, "", "7", true, true},
    {7, "", "7", false, false},
    {7, "", "*", true, true},
    // A proxied context: IPv6 unless it is on the second list, whatever the
    // launch has.
    {7, "7", "", true, true},
    {7, "7", "", false, true},
    {7, "7", "7", true, false},
    {7, "7", "7", false, false},
    // The one next to it is not touched.
    {8, "7", "7", true, true},
    {8, "7", "7", false, false},
    {7, "7,8", "8", false, true},
    {8, "7,8", "8", true, false},
    // "*" is the proxy of the launch, no context's own: a context with no
    // proxy of its own takes the launch's fact, whatever the star and the second
    // list say. Without the rule a star would put every context on the second
    // list, which holds ids only, and give "has IPv6" to a launch with none.
    {0, "*", "", false, false},
    {7, "*", "", false, false},
    {7, "*", "", true, true},
    {7, "*", "7", false, false},
    {7, "*", "*", true, true},
    {0, "*", "*", true, true},
    {0, "*", "*", false, false},
    // The own proxy of a context next to the star: its id decides, and a star
    // in the second list is ignored.
    {7, "*,7", "7", true, false},
    {7, "*,7", "7", false, false},
    {7, "*,7", "", false, true},
    {7, "*,7", "*", false, true},
    {7, "7", "*", false, true},
    {8, "*,7", "7", false, false},
    {8, "*,7", "7", true, true},
    // The default context is "0" in a list.
    {0, "0", "0", true, false},
    {0, "0", "", false, true},
    // Garbage is ignored, as in the first list.
    {7, "7", "x,y,07", true, true},
    {7, "x", "7", false, false},
};

}  // namespace

TEST(StealthDeclaredNetwork, TheExitOfAContextIsTheProxysOrTheLaunchs)
{
  for (const Row& row : kRows) {
    EXPECT_EQ(StealthExitHasIPv6(row.mContext, nsDependentCString(row.mWithProxy),
                                 nsDependentCString(row.mWithoutIPv6),
                                 row.mLaunchHasIPv6),
              row.mExpected)
        << "context " << row.mContext << " proxies [" << row.mWithProxy
        << "] without IPv6 [" << row.mWithoutIPv6 << "] launch "
        << row.mLaunchHasIPv6;
  }
}

TEST(StealthDeclaredNetwork, OnlyAnIdIsAContextsOwnProxy)
{
  // The star of the first list is the proxy of the launch: it is no id.
  EXPECT_FALSE(StealthContextIsListed(7, "*"_ns));
  EXPECT_FALSE(StealthContextIsListed(0, "*"_ns));
  EXPECT_TRUE(StealthContextIsListed(7, "*,7"_ns));
  EXPECT_TRUE(StealthContextIsListed(0, "0"_ns));
  EXPECT_FALSE(StealthContextIsListed(7, "x,07,7 8"_ns));
  EXPECT_FALSE(StealthContextIsListed(7, ""_ns));
}

TEST(StealthDeclaredNetwork, TheFactOfTheLaunchIsTheDeclarationsAndRetailWithout)
{
  // No declaration, or one that does not parse: a browser run by hand is a
  // retail one, which has IPv6 until the OS says otherwise.
  EXPECT_TRUE(StealthLaunchHasIPv6From(nullptr));
  EXPECT_TRUE(StealthLaunchHasIPv6From(""));
  EXPECT_TRUE(StealthLaunchHasIPv6From("no network"));
  EXPECT_TRUE(StealthLaunchHasIPv6From("v4=192.168.1.2;v6=2"));
#ifdef MOZ_WEBRTC
  // The one parser of the declared network (nr_stealth_network.h): the value of
  // v6 is the fact.
  EXPECT_FALSE(StealthLaunchHasIPv6From("v4=192.168.1.2;v6=0"));
  EXPECT_TRUE(StealthLaunchHasIPv6From("v4=192.168.1.2;v6=1"));
#endif
}

TEST(StealthDeclaredNetwork, TheContextIsReadFromTheTwoPrefs)
{
  ContextLists restore;
  ASSERT_EQ(Preferences::SetCString(kWithProxy, "7,8"_ns), NS_OK);
  ASSERT_EQ(Preferences::SetCString(kWithoutIPv6, "8"_ns), NS_OK);
  // A proxied context whose exit has IPv6, and one whose exit has none: the
  // launch of the process does not enter.
  EXPECT_TRUE(StealthContextHasIPv6(7));
  EXPECT_FALSE(StealthContextHasIPv6(8));
  // A context with no proxy of its own goes out with the launch.
  EXPECT_EQ(StealthContextHasIPv6(3), StealthLaunchExitHasIPv6());
  // The list of the exits is read per call: the proxy of 7 loses its IPv6.
  ASSERT_EQ(Preferences::SetCString(kWithoutIPv6, "7,8"_ns), NS_OK);
  EXPECT_FALSE(StealthContextHasIPv6(7));
  // And with no list of proxies the second list says nothing.
  ASSERT_EQ(Preferences::SetCString(kWithProxy, ""_ns), NS_OK);
  EXPECT_EQ(StealthContextHasIPv6(7), StealthLaunchExitHasIPv6());
}

namespace mozilla::net {
namespace {

// An HttpConnectionBase with the connection info of the test and nothing else:
// the hook reads only that.
class FakeHttpConnection final : public HttpConnectionBase {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS

  explicit FakeHttpConnection(nsHttpConnectionInfo* aInfo) { mConnInfo = aInfo; }

  [[nodiscard]] nsresult Activate(nsAHttpTransaction*, uint32_t,
                                  int32_t) override {
    return NS_OK;
  }
  void Close(nsresult, bool) override {}
  bool CanReuse() override { return false; }
  bool CanDirectlyActivate() override { return false; }
  void DontReuse() override {}
  nsAHttpTransaction* Transaction() override { return nullptr; }
  void CloseTransaction(nsAHttpTransaction*, nsresult, bool) override {}
  [[nodiscard]] nsresult OnHeadersAvailable(nsAHttpTransaction*,
                                            nsHttpRequestHead*,
                                            nsHttpResponseHead*,
                                            bool*) override {
    return NS_OK;
  }
  [[nodiscard]] nsresult TakeTransport(nsISocketTransport**,
                                       nsIAsyncInputStream**,
                                       nsIAsyncOutputStream**) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  void PrintDiagnostics(nsCString&) override {}
  bool TestJoinConnection(const nsACString&, int32_t) override { return false; }
  bool JoinConnection(const nsACString&, int32_t) override { return false; }
  void GetTLSSocketControl(nsITLSSocketControl** aResult) override {
    *aResult = nullptr;
  }
  [[nodiscard]] nsresult ResumeSend() override { return NS_OK; }
  [[nodiscard]] nsresult ResumeRecv() override { return NS_OK; }
  [[nodiscard]] nsresult ForceSend() override { return NS_OK; }
  [[nodiscard]] nsresult ForceRecv() override { return NS_OK; }
  HttpVersion Version() override { return HttpVersion::v3_0; }
  bool LastTransactionExpectedNoContent() override { return false; }
  void SetLastTransactionExpectedNoContent(bool) override {}
  int64_t BytesWritten() override { return 0; }
  bool IsPersistent() override { return true; }
  bool IsReused() override { return false; }
  [[nodiscard]] nsresult PushBack(const char*, uint32_t) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  void SetEvent(nsresult) override {}
  nsresult GetSelfAddr(NetAddr* aAddr) override {
    *aAddr = NetAddr();
    return NS_OK;
  }
  nsresult GetPeerAddr(NetAddr* aAddr) override {
    *aAddr = NetAddr();
    return NS_OK;
  }
  bool ResolvedByTRR() override { return false; }
  nsIRequest::TRRMode EffectiveTRRMode() override {
    return nsIRequest::TRR_DEFAULT_MODE;
  }
  TRRSkippedReason TRRSkipReason() override {
    return nsITRRSkipReason::TRR_UNSET;
  }
  bool GetEchConfigUsed() override { return false; }
  PRIntervalTime LastWriteTime() override { return 0; }
  [[nodiscard]] nsresult CreateTunnelStream(nsAHttpTransaction*,
                                            HttpConnectionBase**,
                                            bool) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }

 private:
  ~FakeHttpConnection() = default;
};

NS_IMPL_ISUPPORTS(FakeHttpConnection, nsISupportsWeakReference)

// A connection of the user context 7 to an origin, through the proxy given
// (SOCKS5, or MASQUE: an HTTP/3 proxy; nullptr: no proxy), as the proxy service
// makes the proxy info.
already_AddRefed<HttpConnectionBase> MakeConnection(const char* aProxyType) {
  RefPtr<nsProxyInfo> proxy;
  if (aProxyType) {
    nsCOMPtr<nsIProtocolProxyService> ps =
        do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    nsCOMPtr<nsIProxyInfo> info;
    nsresult rv = NS_ERROR_FAILURE;
    if (ps && "masque"_ns.Equals(aProxyType)) {
      rv = ps->NewMASQUEProxyInfo("gw.test"_ns, 8443,
                                  "https://gw.test:8443/.well-known/masque/udp/{target_host}/{target_port}/"_ns,
                                  ""_ns, ""_ns, 0, UINT32_MAX, nullptr,
                                  getter_AddRefs(info));
    } else if (ps) {
      rv = ps->NewProxyInfoWithAuth(nsDependentCString(aProxyType),
                                    "gw.test"_ns, 1080, ""_ns, ""_ns, ""_ns,
                                    ""_ns, 0, UINT32_MAX, nullptr,
                                    getter_AddRefs(info));
    }
    if (NS_FAILED(rv) || !info) {
      return nullptr;
    }
    proxy = static_cast<nsProxyInfo*>(info.get());
  }
  OriginAttributes attrs;
  attrs.mUserContextId = 7;
  RefPtr<nsHttpConnectionInfo> ci = new nsHttpConnectionInfo(
      "origin.test"_ns, 443, ""_ns, ""_ns, proxy, attrs, true, true);
  return do_AddRef(new FakeHttpConnection(ci));
}

NetAddr PeerAt(const char* aText) {
  NetAddr addr;
  EXPECT_TRUE(NS_SUCCEEDED(addr.InitFromString(nsDependentCString(aText), 443)))
      << aText;
  return addr;
}

}  // namespace

// The hook of HttpConnectionUDP::InitCommon. The context 7 has a proxy of its
// own; whether its exit has IPv6 is the second list. A connection behind a
// SOCKS5 proxy is refused when the exit has none, as a direct one is. The peer
// of a connection to an HTTP/3 proxy (MASQUE) is the proxy itself
// (HttpConnectionUDP::Init takes the port of the proxy), not the destination
// behind it, and it is not refused.
TEST(StealthDeclaredNetwork, AnHttp3PeerBehindASocksProxyIsUnreachableWhenTheExitHasNoIPv6)
{
  ContextLists restore;
  ASSERT_EQ(Preferences::SetCString(::kWithProxy, "7"_ns), NS_OK);
  ASSERT_EQ(Preferences::SetCString(::kWithoutIPv6, "7"_ns), NS_OK);
  ASSERT_FALSE(StealthContextHasIPv6(7));

  RefPtr<HttpConnectionBase> socks = MakeConnection("socks");
  ASSERT_TRUE(socks);
  ASSERT_TRUE(socks->ConnectionInfo()->UsingProxy());
  ASSERT_FALSE(socks->ConnectionInfo()->IsHttp3ProxyConnection());
  RefPtr<HttpConnectionBase> direct = MakeConnection(nullptr);
  ASSERT_TRUE(direct);
  ASSERT_FALSE(direct->ConnectionInfo()->UsingProxy());
  RefPtr<HttpConnectionBase> masque = MakeConnection("masque");
  ASSERT_TRUE(masque);
  ASSERT_TRUE(masque->ConnectionInfo()->IsHttp3ProxyConnection());
  NetAddr v6 = PeerAt("2606:4700:4700::1111");
  NetAddr v4 = PeerAt("192.0.2.4");

  EXPECT_TRUE(StealthUdpPeerRefused(socks, v6, false));
  // The control that was the rule: a direct connection answers the same.
  EXPECT_TRUE(StealthUdpPeerRefused(direct, v6, false));
  // The peer of a connection to an HTTP/3 proxy is the proxy: not refused.
  EXPECT_FALSE(StealthUdpPeerRefused(masque, v6, false));
  // Inside a tunnel the peer is the tunnel's: not refused.
  EXPECT_FALSE(StealthUdpPeerRefused(socks, v6, true));
  // An IPv4 peer is not a question of the exit.
  EXPECT_FALSE(StealthUdpPeerRefused(socks, v4, false));
  // A class the TCP rule answers with something else than "no route".
  EXPECT_FALSE(StealthUdpPeerRefused(socks, PeerAt("fe80::1"), false));

  // The exit of the context has IPv6 (the context is on the first list only):
  // nothing is refused.
  ASSERT_EQ(Preferences::SetCString(::kWithoutIPv6, ""_ns), NS_OK);
  ASSERT_TRUE(StealthContextHasIPv6(7));
  EXPECT_FALSE(StealthUdpPeerRefused(socks, v6, false));
  EXPECT_FALSE(StealthUdpPeerRefused(direct, v6, false));
}

}  // namespace mozilla::net
