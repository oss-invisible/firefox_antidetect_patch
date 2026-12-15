/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The first observation of an exit (dom/media/webrtc/transport/StealthExitStun.h), the parts that decide before anything is sent:
// which servers the pref lists, which exits have a road for UDP, and under which key an exit is kept. The suite is
// StealthDeclaredNetwork, which the candidate's gtest filter runs; the binding itself (the answer that writes the deposit, the wait that
// ends with none) is in dom/media/webrtc/transport/test/gtest/TestStealthExitStunBinding.cpp, which needs nICEr's headers.
// Red on the old code: none of these functions existed, and no exit was observed.

#ifdef MOZ_WEBRTC

#  include <string.h>

#  include <string>
#  include <vector>

#  include "StealthPcUdpProxy.h"
#  include "gtest/gtest.h"
#  include "mozilla/Preferences.h"
#  include "nsCOMPtr.h"
#  include "nsIProtocolProxyService.h"
#  include "nsIProxyInfo.h"
#  include "nsNetCID.h"
#  include "nsSOCKSUDPIOLayer.h"
#  include "nsServiceManagerUtils.h"
#  include "nsString.h"
#  include "transport/StealthExitStun.h"

namespace mozilla {
namespace {

// The servers of a list as "ip|port" strings, in the order the function gives them.
std::vector<std::string> Servers(const char* aList) {
  std::vector<std::string> out;
  for (const StealthExitStunServer& server : StealthExitStunServersFrom(nsDependentCString(aList))) {
    out.push_back(std::string(server.mIp.get()) + "|" + std::to_string(server.mPort));
  }
  return out;
}

// The proxy info the proxy service of the browser builds for a proxy (what Juggler gives, SessionRoute.js).
// Only SOCKS and SOCKS4 take credentials: for the other types the service refuses them (NS_ERROR_NOT_IMPLEMENTED) and gives no info.
nsCOMPtr<nsIProxyInfo> ProxyInfo(const char* aType, uint32_t aFlags) {
  const bool auth = !strcmp(aType, "socks") || !strcmp(aType, "socks4");
  nsCOMPtr<nsIProtocolProxyService> service = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
  nsCOMPtr<nsIProxyInfo> info;
  if (!service || NS_FAILED(service->NewProxyInfoWithAuth(nsDependentCString(aType), "gw.test"_ns, 1080, auth ? "alice"_ns : ""_ns,
                                                         auth ? "secret"_ns : ""_ns, ""_ns, ""_ns, aFlags, UINT32_MAX, nullptr,
                                                         getter_AddRefs(info)))) {
    ADD_FAILURE() << "no proxy info for " << aType;
  }
  return info;
}

constexpr const char* kPref = "stealthfox.network.exit_stun_servers";

// The pref as it was, put back at the end of a test.
struct PrefSaved {
  nsAutoCString mOld;
  bool mHad;
  PrefSaved() : mHad(NS_SUCCEEDED(Preferences::GetCString(kPref, mOld))) {}
  ~PrefSaved() {
    if (mHad) {
      Preferences::SetCString(kPref, mOld);
    } else {
      Preferences::ClearUser(kPref);
    }
  }
};

}  // namespace

TEST(StealthDeclaredNetwork, TheStunServersOfAListAreItsIPv6LiteralsInTheOrderWritten)
{
  EXPECT_EQ((std::vector<std::string>{"2001:db8::1|3478", "2001:db8::2|19302"}),
            Servers("[2001:db8::1]:3478,[2001:db8::2]:19302"));
  // The order is the one written, whatever the addresses are.
  EXPECT_EQ((std::vector<std::string>{"2001:db8::2|1", "2001:db8::1|65535"}), Servers("[2001:db8::2]:1,[2001:db8::1]:65535"));
  // Whitespace around an entry is nothing.
  EXPECT_EQ((std::vector<std::string>{"2001:db8::1|3478", "2001:db8::2|19302"}),
            Servers("  [2001:db8::1]:3478 ,\t[2001:db8::2]:19302\n"));
  // Control: an empty list and a list of IPv4 entries have no server.
  EXPECT_TRUE(Servers("").empty());
  EXPECT_TRUE(Servers("192.0.2.1:3478,198.51.100.2:19302").empty());
}

TEST(StealthDeclaredNetwork, AnIPv4EntryAndAMalformedEntryAreIgnoredAndHideNothingAroundThem)
{
  // Each of these is no server.
  for (const char* bad :
       {",", "[2001:db8::1]", "[2001:db8::1]:", "[2001:db8::1]:0", "[2001:db8::1]:65536", "[2001:db8::1]:34x8", "[2001:db8::1]:-1",
        "[2001:db8::1] :3478", "2001:db8::1:3478", "[2001:db8::1:3478", "]2001:db8::1[:3478", "[::]:3478", "[not-an-ip]:3478",
        "[]:3478", "[192.0.2.1]:3478", "192.0.2.1:3478", "stun.example.com:3478", "[stun.example.com]:3478", "[2001:db8::1]:3478:1"}) {
    EXPECT_TRUE(Servers(bad).empty()) << bad;
  }
  // They sit between good entries, and the good entries are all there.
  EXPECT_EQ((std::vector<std::string>{"2001:db8::1|3478", "2001:db8::2|19302", "2001:db8::3|1"}),
            Servers("[bad]:1,[2001:db8::1]:3478,192.0.2.1:3478,junk,[2001:db8::2]:19302,,[::]:9,[2001:db8::3]:1,[2001:db8::4]"));
}

TEST(StealthDeclaredNetwork, TheStunServersOfThePrefAreWhatThePrefSaysAndNothingWithoutIt)
{
  PrefSaved saved;
  ASSERT_EQ(NS_OK, Preferences::SetCString(kPref, "192.0.2.1:3478,[2001:db8::5]:3478"_ns));
  const nsTArray<StealthExitStunServer> servers = StealthExitStunServers();
  ASSERT_EQ(1u, servers.Length());
  EXPECT_STREQ("2001:db8::5", servers[0].mIp.get());
  EXPECT_EQ(3478, servers[0].mPort);
  EXPECT_TRUE(StealthExitStunServersText().EqualsLiteral("192.0.2.1:3478,[2001:db8::5]:3478"));
  // Control: with no value, and with only an IPv4 entry, there is no server, so no binding.
  Preferences::ClearUser(kPref);
  EXPECT_TRUE(StealthExitStunServers().IsEmpty());
  ASSERT_EQ(NS_OK, Preferences::SetCString(kPref, "192.0.2.1:3478"_ns));
  EXPECT_TRUE(StealthExitStunServers().IsEmpty());
}

TEST(StealthDeclaredNetwork, OnlyAnExitWithIPv6AndAWayForUDPIsObserved)
{
  // The direct road of this machine: no proxy info.
  EXPECT_EQ(StealthExitRoad::Direct, StealthExitPlanOf(nullptr, true).mRoad);
  // A SOCKS5 proxy the session measured coherent for UDP: a relay, with the endpoint and the credentials of the proxy.
  const StealthExitPlan relay = StealthExitPlanOf(ProxyInfo("socks", nsIProxyInfo::CARRIES_COHERENT_UDP).get(), true);
  EXPECT_EQ(StealthExitRoad::Relay, relay.mRoad);
  EXPECT_TRUE(relay.mHost.EqualsLiteral("gw.test"));
  EXPECT_EQ(1080, relay.mPort);
  EXPECT_TRUE(relay.mUser.EqualsLiteral("alice"));
  EXPECT_TRUE(relay.mPass.EqualsLiteral("secret"));

  // Control, one by one: the same exits without IPv6 observe nothing.
  EXPECT_EQ(StealthExitRoad::None, StealthExitPlanOf(nullptr, false).mRoad);
  EXPECT_EQ(StealthExitRoad::None, StealthExitPlanOf(ProxyInfo("socks", nsIProxyInfo::CARRIES_COHERENT_UDP).get(), false).mRoad);
  // A SOCKS5 proxy that is not measured coherent is a router that drops UDP: nothing.
  EXPECT_EQ(StealthExitRoad::None, StealthExitPlanOf(ProxyInfo("socks", 0).get(), true).mRoad);
  // Any other kind of proxy carries no UDP, whatever its flags say.
  for (const char* type : {"http", "https", "socks4"}) {
    EXPECT_EQ(StealthExitRoad::None, StealthExitPlanOf(ProxyInfo(type, 0).get(), true).mRoad) << type;
    EXPECT_EQ(StealthExitRoad::None, StealthExitPlanOf(ProxyInfo(type, nsIProxyInfo::CARRIES_COHERENT_UDP).get(), true).mRoad) << type;
  }
  // And what is not observed has no key.
  nsCString key;
  EXPECT_FALSE(StealthExitKeyOfPlan(StealthExitPlanOf(ProxyInfo("http", 0).get(), true), &key));
}

TEST(StealthDeclaredNetwork, TheExitOfAPlanIsTheKeyOfThePoolOfItsRelayAndTheDirectRoadIsTheEmptyKey)
{
  nsCString key;
  ASSERT_TRUE(StealthExitKeyOfPlan(StealthExitPlanOf(nullptr, true), &key));
  EXPECT_TRUE(key.IsEmpty()) << "the direct road";

  const StealthExitPlan plan = StealthExitPlanOf(ProxyInfo("socks", nsIProxyInfo::CARRIES_COHERENT_UDP).get(), true);
  nsCString relayKey;
  ASSERT_TRUE(StealthExitKeyOfPlan(plan, &relayKey));
  EXPECT_FALSE(relayKey.IsEmpty());
  // It is the key the pool of associations of that proxy has: the same four strings, so the same pool.
  net::PcUdpSocks5Info info;
  info.mHost = "gw.test"_ns;
  info.mPort = 1080;
  info.mUser = "alice"_ns;
  info.mPass = "secret"_ns;
  EXPECT_TRUE(net::StealthSocksUdpPoolKey(info).Equals(relayKey));
  // Control: another port, another user, another password, another host are another pool, so another exit.
  net::PcUdpSocks5Info other = info;
  other.mPort = 1081;
  EXPECT_FALSE(net::StealthSocksUdpPoolKey(other).Equals(relayKey));
  other = info;
  other.mUser = "bob"_ns;
  EXPECT_FALSE(net::StealthSocksUdpPoolKey(other).Equals(relayKey));
  other = info;
  other.mPass = "other"_ns;
  EXPECT_FALSE(net::StealthSocksUdpPoolKey(other).Equals(relayKey));
  other = info;
  other.mHost = "gw2.test"_ns;
  EXPECT_FALSE(net::StealthSocksUdpPoolKey(other).Equals(relayKey));
  EXPECT_FALSE(key.Equals(relayKey));
}

}  // namespace mozilla

#endif  // MOZ_WEBRTC
