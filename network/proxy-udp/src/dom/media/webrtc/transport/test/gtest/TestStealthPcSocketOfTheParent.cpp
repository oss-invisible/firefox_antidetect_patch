/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/proxy-udp)
// STEALTH-HOOK(fingerprint/webrtc/declared-network)
//
// The UDP sockets of a PeerConnection of a content process are born in the parent: the content asks for them over PUDPSocket, and
// UDPSocketParent makes an nsUDPSocket. The road of the proxy of their context and the declared address are properties of that socket,
// made there. These tests make the real actor, with the STUN filter the PBackground constructor gives it, and look at the real socket:
//
//   * MAI DIRETTO: a socket whose context was never told, or whose road is Blocked, is born and sends nothing; a SOCKS5 road sends
//     through the relay and nowhere else.
//   * the declared address: a socket bound to it listens on the wildcard and reports the declared address; an address that was not
//     declared is refused; a port another socket holds gives the next one.
//   * the browser's own sockets: two of them talk on the loopback and each sees the other's declared address.
//
// No channel is open on the actor: what it sends to the content is dropped with a warning, so the bind result is read from the actor
// itself, and what it receives through the filter the test puts in place of its own.

#include "gtest/gtest.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "StealthTestNet.h"
#include "StealthPcUdpProxy.h"
#include "StealthPcUdpRoad.h"
#include "mozilla/RefPtr.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/TimeStamp.h"
#include "mozilla/dom/network/UDPSocketParent.h"
#include "mozilla/ipc/PBackgroundParent.h"
#include "mozilla/net/DNS.h"
#include "nr_stealth_network.h"
#include "nsCOMPtr.h"
#include "nsISocketFilter.h"
#include "nsIUDPSocket.h"
#include "nsPrintfCString.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsThreadUtils.h"
#include "prenv.h"

namespace mozilla {
namespace {

using ::stealthtest::HostAddressString;
using ::stealthtest::PlainSocketOnAnyPort;
using ::stealthtest::PortOf;
using ::stealthtest::UdpCarryingSocks;

// The members of the actor the tests read: an explicit instantiation may name a private member, so no line of Mozilla changes for it.
template <typename Tag, typename Tag::Type Member>
struct Reach {
  friend typename Tag::Type ReachOf(Tag) { return Member; }
};
struct SocketOfTheActor {
  using Type = nsCOMPtr<nsIUDPSocket> dom::UDPSocketParent::*;
  friend Type ReachOf(SocketOfTheActor);
};
struct FilterOfTheActor {
  using Type = nsCOMPtr<nsISocketFilter> dom::UDPSocketParent::*;
  friend Type ReachOf(FilterOfTheActor);
};
struct AddressOfTheActor {
  using Type = UDPAddressInfo dom::UDPSocketParent::*;
  friend Type ReachOf(AddressOfTheActor);
};
template struct Reach<SocketOfTheActor, &dom::UDPSocketParent::mSocket>;
template struct Reach<FilterOfTheActor, &dom::UDPSocketParent::mFilter>;
template struct Reach<AddressOfTheActor, &dom::UDPSocketParent::mAddress>;

// What the parser of STEALTHFOX_WEBRTC_NETWORK reads in the parent, for one test.
class DeclaredNetwork final {
 public:
  explicit DeclaredNetwork(const std::string& aIPv4) {
    const char* before = PR_GetEnv("STEALTHFOX_WEBRTC_NETWORK");
    mHad = before != nullptr;
    mBefore = before ? before : "";
    const std::string declaration = "v4=" + aIPv4 + ";v6=0";
    int hasIPv6 = 0;
    mOk = nr_stealth_declared_has_ipv6(declaration.c_str(), &hasIPv6) == 0;
    Set(declaration.c_str());
  }
  ~DeclaredNetwork() { Set(mHad ? mBefore.c_str() : ""); }
  DeclaredNetwork(const DeclaredNetwork&) = delete;
  DeclaredNetwork& operator=(const DeclaredNetwork&) = delete;
  // False when the parser refuses the declaration: a test under it would be about no network at all.
  bool Ok() const { return mOk; }

 private:
  static void Set(const char* aValue) {
#ifdef XP_WIN
    _putenv_s("STEALTHFOX_WEBRTC_NETWORK", aValue);
#else
    setenv("STEALTHFOX_WEBRTC_NETWORK", aValue, 1);
#endif
  }
  bool mHad = false;
  bool mOk = false;
  std::string mBefore;
};

// The roads of the contexts are a table of the process: a test leaves none behind.
struct NoRoadLeftBehind {
  ~NoRoadLeftBehind() { net::StealthPcUdpRoadForgetAllForTests(); }
};

// A private address that no interface of the machine has: the declared one, when the test must tell it from the host's own.
constexpr char kNotOfThisHost[] = "10.213.77.201";

// A STUN binding request, the one datagram the parent's filter lets out to a peer it does not know yet.
constexpr uint8_t kStunRequest[20] = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42, 's',  't',
                                      'e',  'a',  'l',  't',  'h',  '-',  'p',  'c',  '-',  '1'};

// Runs what the main thread has waiting: the sockets of the actor deliver there.
void Drain(uint32_t aMs) {
  bool done = false;
  (void)NS_DelayedDispatchToCurrentThread(NS_NewRunnableFunction("StealthDrain", [&done] { done = true; }), aMs);
  SpinEventLoopUntil("StealthDrain"_ns, [&done] { return done; });
}

// The first datagram at aSocket within aMs.
bool Heard(PRFileDesc* aSocket, uint32_t aMs, std::vector<uint8_t>* aOut = nullptr) {
  const TimeStamp deadline = TimeStamp::Now() + TimeDuration::FromMilliseconds(aMs);
  uint8_t buf[1500];
  do {
    PRNetAddr from;
    const int32_t n = PR_RecvFrom(aSocket, buf, sizeof(buf), 0, &from, PR_MillisecondsToInterval(10));
    if (n > 0) {
      if (aOut) {
        aOut->assign(buf, buf + n);
      }
      return true;
    }
    NS_ProcessPendingEvents(nullptr);
  } while (TimeStamp::Now() < deadline);
  return false;
}

// Gives the actor the context as the content's PUDPSocket message does. A build that has no such message has nothing to give it to:
// the test then shows what a socket born without it does.
template <typename Actor>
void GiveContext(Actor* aActor, uint32_t aContext) {
  if constexpr (requires { aActor->RecvStealthContext(aContext); }) {
    (void)aActor->RecvStealthContext(aContext);
  }
}

// The actor of a PeerConnection socket as BackgroundParentImpl makes it: no principal, the STUN filter.
class PcSocket final {
 public:
  PcSocket() : mActor(new dom::UDPSocketParent(static_cast<mozilla::ipc::PBackgroundParent*>(nullptr))) {
    mOk = mActor->Init(nullptr, "stun"_ns);
  }
  ~PcSocket() {
    (void)mActor->RecvClose();
    Drain(100);
  }
  PcSocket(const PcSocket&) = delete;
  PcSocket& operator=(const PcSocket&) = delete;

  dom::UDPSocketParent* Actor() const { return mActor; }
  bool Ok() const { return mOk; }
  void Bind(const std::string& aHost, uint16_t aPort) {
    (void)mActor->RecvBind(UDPAddressInfo(nsCString(aHost.c_str()), aPort), false, false, 0, 0);
  }
  // Whether the bind made a socket.
  bool Born() const { return !!(mActor.get()->*ReachOf(SocketOfTheActor{})); }
  // What the content is told the socket is.
  std::string Address() const { return (mActor.get()->*ReachOf(AddressOfTheActor{})).addr().get(); }
  uint16_t Port() const { return (mActor.get()->*ReachOf(AddressOfTheActor{})).port(); }
  void Send(const std::string& aHost, uint16_t aPort) {
    net::NetAddr to;
    ASSERT_EQ(NS_OK, to.InitFromString(nsCString(aHost.c_str()), aPort));
    nsTArray<uint8_t> data;
    data.AppendElements(kStunRequest, sizeof(kStunRequest));
    (void)mActor->RecvOutgoingData(UDPData(std::move(data)), UDPSocketAddr(to));
  }

 private:
  RefPtr<dom::UDPSocketParent> mActor;
  bool mOk = false;
};

// Notes where each incoming datagram of a socket comes from, and lets none go to the content.
class SourceNotingFilter final : public nsISocketFilter {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_IMETHOD FilterPacket(const net::NetAddr* aRemote, const uint8_t* aData, uint32_t aLen, int32_t aDirection,
                          bool* aAllowed) override {
    if (aDirection == nsISocketFilter::SF_INCOMING) {
      nsCString from;
      aRemote->ToAddrPortString(from);
      mFrom.push_back(from.get());
    }
    *aAllowed = false;
    return NS_OK;
  }
  std::vector<std::string> mFrom;

 private:
  ~SourceNotingFilter() = default;
};
NS_IMPL_ISUPPORTS(SourceNotingFilter, nsISocketFilter)

// A receiver at the host's own address, on a port the STUN filter lets a datagram go to (it refuses the well-known ones).
struct Witness {
  Witness() : mSocket(PlainSocketOnAnyPort()), mHost(HostAddressString()), mPort(PortOf(mSocket)) {}
  ~Witness() { PR_Close(mSocket); }
  Witness(const Witness&) = delete;
  Witness& operator=(const Witness&) = delete;
  // The laboratory hears a direct datagram: without this a test that expects silence proves nothing.
  bool HearsAPlainSocket() const {
    PRNetAddr to;
    EXPECT_EQ(PR_SUCCESS, PR_StringToNetAddr(mHost.c_str(), &to));
    to.inet.port = PR_htons(mPort);
    PRFileDesc* plain = PR_NewUDPSocket();
    EXPECT_EQ(4, PR_SendTo(plain, "ping", 4, 0, &to, PR_INTERVAL_NO_WAIT));
    PR_Close(plain);
    return Heard(mSocket, 2000);
  }
  PRFileDesc* mSocket;
  std::string mHost;
  uint16_t mPort;
};

// A plain socket on a port of the dynamic range, the only ports after which the next one is tried: a system can give a
// socket bound to port 0 one below it (the default range of Linux starts at 32768).
PRFileDesc* PlainSocketInTheDynamicRange() {
  for (uint32_t port = StealthHostPorts::kFirst; port <= StealthHostPorts::kLast; ++port) {
    PRFileDesc* s = PR_NewUDPSocket();
    PRNetAddr any;
    PR_InitializeNetAddr(PR_IpAddrAny, static_cast<uint16_t>(port), &any);
    if (PR_Bind(s, &any) == PR_SUCCESS) {
      return s;
    }
    PR_Close(s);
  }
  return nullptr;
}

}  // namespace

// A socket whose context the content never told: the layer is there all the same, with no road it is Blocked.
TEST(StealthPcSocketOfTheParent, ASocketWhoseContextWasNeverToldIsBornAndSendsNothing)
{
  Witness witness;
  DeclaredNetwork network(witness.mHost);
  ASSERT_TRUE(network.Ok()) << "the address of this host is not private: " << witness.mHost;
  ASSERT_GT(witness.mPort, 10080) << "the STUN filter refuses this port";
  NoRoadLeftBehind roads;
  {
    PcSocket pc;
    ASSERT_TRUE(pc.Ok());
    pc.Bind(witness.mHost, 0);
    ASSERT_TRUE(pc.Born()) << "the socket of the PeerConnection could not be born";
    pc.Send(witness.mHost, witness.mPort);
    EXPECT_FALSE(Heard(witness.mSocket, 500))
        << "a datagram of a PeerConnection whose proxy is not known went out direct: the socket of the parent has no layer";
  }
  EXPECT_TRUE(witness.HearsAPlainSocket());
}

TEST(StealthPcSocketOfTheParent, ASocketOfAContextWithABlockedRoadIsBornAndSendsNothing)
{
  Witness witness;
  DeclaredNetwork network(witness.mHost);
  ASSERT_TRUE(network.Ok()) << "the address of this host is not private: " << witness.mHost;
  ASSERT_GT(witness.mPort, 10080) << "the STUN filter refuses this port";
  NoRoadLeftBehind roads;
  net::StealthPcUdpRoadKeep(true, 41, net::PcUdpRoadState::Declared, net::PcUdpProxy::Kind::Blocked,
                            net::PcUdpProxy::Socks5Info());
  {
    PcSocket pc;
    ASSERT_TRUE(pc.Ok());
    GiveContext(pc.Actor(), 41);
    pc.Bind(witness.mHost, 0);
    ASSERT_TRUE(pc.Born()) << "the socket of the PeerConnection could not be born";
    pc.Send(witness.mHost, witness.mPort);
    EXPECT_FALSE(Heard(witness.mSocket, 500))
        << "a datagram of a PeerConnection behind a proxy without UDP went out direct: the socket of the parent has no road";
  }
  EXPECT_TRUE(witness.HearsAPlainSocket());
}

TEST(StealthPcSocketOfTheParent, ASocketOfAContextWithASocks5RoadSendsThroughTheRelayAndNowhereElse)
{
  Witness witness;
  DeclaredNetwork network(witness.mHost);
  ASSERT_TRUE(network.Ok()) << "the address of this host is not private: " << witness.mHost;
  ASSERT_GT(witness.mPort, 10080) << "the STUN filter refuses this port";
  UdpCarryingSocks proxy;
  NoRoadLeftBehind roads;
  net::PcUdpProxy::Socks5Info socks;
  socks.mHost = "127.0.0.1"_ns;
  socks.mPort = proxy.Port();
  net::StealthPcUdpRoadKeep(true, 42, net::PcUdpRoadState::Declared, net::PcUdpProxy::Kind::Socks5, socks);
  {
    PcSocket pc;
    ASSERT_TRUE(pc.Ok());
    GiveContext(pc.Actor(), 42);
    pc.Bind(witness.mHost, 0);
    ASSERT_TRUE(pc.Born()) << "the socket of the PeerConnection could not be born";
    pc.Send(witness.mHost, witness.mPort);
    std::vector<uint8_t> atRelay;
    ASSERT_TRUE(Heard(proxy.Relay(), 5000, &atRelay))
        << "the datagram did not reach the relay of the context's proxy: the socket of the parent has no road";
    // RFC 1928 section 7: two reserved bytes, the fragment, the address type (IPv4), the destination, then the data.
    ASSERT_EQ(10 + sizeof(kStunRequest), atRelay.size());
    EXPECT_EQ(1, atRelay[3]);
    EXPECT_EQ(witness.mPort, (atRelay[8] << 8) | atRelay[9]);
    EXPECT_EQ(0, std::memcmp(atRelay.data() + 10, kStunRequest, sizeof(kStunRequest)));
    EXPECT_FALSE(Heard(witness.mSocket, 200)) << "the datagram also went out direct";
  }
}

// The declared address is not one of the machine's: the socket listens on the wildcard and tells the content the declared one.
TEST(StealthPcSocketOfTheParent, ASocketBoundToTheDeclaredAddressIsBornAndReportsIt)
{
  DeclaredNetwork network(kNotOfThisHost);
  ASSERT_TRUE(network.Ok());
  PcSocket pc;
  ASSERT_TRUE(pc.Ok());
  pc.Bind(kNotOfThisHost, 0);
  ASSERT_TRUE(pc.Born()) << "a socket bound to the declared address could not be born: it was bound as an address of the host";
  EXPECT_EQ(std::string(kNotOfThisHost), pc.Address());
  EXPECT_NE(0, pc.Port());
}

TEST(StealthPcSocketOfTheParent, AnAddressThatWasNotDeclaredIsRefused)
{
  DeclaredNetwork network(kNotOfThisHost);
  ASSERT_TRUE(network.Ok());
  PcSocket pc;
  ASSERT_TRUE(pc.Ok());
  pc.Bind(HostAddressString(), 0);
  EXPECT_FALSE(pc.Born()) << "a content process bound a socket to the address of the host";
}

TEST(StealthPcSocketOfTheParent, APortAnotherSocketHoldsGivesTheNextOne)
{
  const std::string host = HostAddressString();
  DeclaredNetwork network(host);
  ASSERT_TRUE(network.Ok()) << "the address of this host is not private: " << host;
  PRFileDesc* holder = PlainSocketInTheDynamicRange();
  ASSERT_TRUE(holder) << "every port of the dynamic range is held";
  const uint16_t busy = PortOf(holder);
  {
    PcSocket pc;
    ASSERT_TRUE(pc.Ok());
    pc.Bind(host, busy);
    ASSERT_TRUE(pc.Born()) << "a busy port ended the socket instead of giving the next one";
    EXPECT_NE(busy, pc.Port());
    EXPECT_NE(0, pc.Port());
  }
  PR_Close(holder);
}

// Two sockets of the browser on one machine see each other's LAN address: here the declared one, over the kernel's loopback.
TEST(StealthPcSocketOfTheParent, TwoSocketsOfTheBrowserSeeEachOthersDeclaredAddress)
{
  DeclaredNetwork network(kNotOfThisHost);
  ASSERT_TRUE(network.Ok());
  PcSocket a;
  PcSocket b;
  ASSERT_TRUE(a.Ok() && b.Ok());
  a.Bind(kNotOfThisHost, 0);
  b.Bind(kNotOfThisHost, 0);
  ASSERT_TRUE(a.Born() && b.Born()) << "a socket bound to the declared address could not be born";
  RefPtr<SourceNotingFilter> atB = new SourceNotingFilter();
  b.Actor()->*ReachOf(FilterOfTheActor{}) = atB;
  a.Send(kNotOfThisHost, b.Port());
  const TimeStamp deadline = TimeStamp::Now() + TimeDuration::FromMilliseconds(5000);
  while (atB->mFrom.empty() && TimeStamp::Now() < deadline) {
    Drain(20);
  }
  ASSERT_FALSE(atB->mFrom.empty()) << "a datagram between two sockets of the browser did not arrive";
  EXPECT_EQ(std::string(nsPrintfCString("%s:%u", kNotOfThisHost, a.Port()).get()), atB->mFrom[0]);
}

}  // namespace mozilla
