/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(fingerprint/webrtc/declared-network)
//
// The first observation of an exit (StealthExitStun.h), the binding itself: a STUN binding request over a real socket of ICE to a STUN
// server on the loopback (a peer that nICEr's client refuses, as ICE does, unless the test says it may: StealthExitStunAllowLoopbackForTests),
// the answer decoded by nICEr's own client, and what it says kept in the deposit under the key of the exit it was asked on. The suite is
// StealthDeclaredNetwork, which the candidate's gtest filter runs. The decisions made before anything is sent (the servers of the pref,
// the road of an exit, the key) are in netwerk/test/gtest/TestStealthExitStun.cpp.
//
// No test here measures a time or waits for one. The fake server counts the requests it receives and answers the one the test says; a
// test that has to follow the transmits of nICEr's client one by one gives the client a retransmission timeout that never runs and makes
// each transmit itself (StealthExitStunForceTransmitForTests: nICEr's own forced retransmission), then looks at what the command has
// done after the server has seen that request; a test that has to see the client end by itself gives it a timeout of a millisecond and
// waits for the end event. What is asserted is outcomes and counts of requests.
//
//   the command      answers false when the client makes its fifth transmit toward a server (the end of its first four waits) and
//                    not before; true at once when the answer to the first request comes;
//   an answer later  one that comes after that false is kept in the deposit all the same (the binding goes on);
//   no answer        a silent server gets exactly as many requests as the client makes (its registry value), and no deposit;
//   all at once      every server is asked from the start and the first answer wins, whatever its place in the list;
//   the guard        the last resort of the parent ends the wait with false, and a late answer breaks nothing;
//   no IPv6 answer   an address that is not IPv6 is not an observation of the IPv6 address of the exit;
//   a real gathering  the srflx candidate of a real ICE gathering (nICEr's own callback of the end of the binding) keeps the IPv6 address
//                    its server answered for the exit of its PeerConnection; the host address of the next gathering stays the one
//                    the road of its context carries.
// Red on the old code: nothing asked the server, the deposit stayed empty, and the command waited for the end of the client; and the
// callback of the srflx candidate copied the mapped address without keeping it, so the deposit stayed the address it had.

#include "gtest/gtest.h"

#include <string.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// nICEr is C++: its headers are not wrapped in extern "C".
// clang-format off
#include "nr_stealth_nicer_config.h"
#include <csi_platform.h>
#include "nr_api.h"
#include "registry.h"
#include "transport_addr.h"
#include "nr_socket.h"
#include "local_addr.h"
#include "ice_ctx.h"
#include "ice_reg.h"
#include "stun_client_ctx.h"
#include "stun_build.h"
#include "stun_codec.h"
#include "stun_msg.h"
#include "stun_reg.h"
// clang-format on

#include "StealthExitReflex.h"
#include "StealthExitStun.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/SyncRunnable.h"
#include "nr_stealth_network.h"
#include "nricectx.h"
#include "nricemediastream.h"
#include "nsIEventTarget.h"
#include "nsNetCID.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"
#include "nsThreadUtils.h"
#include "nss.h"
#include "prio.h"
#include "prnetdb.h"

namespace mozilla {
namespace {

const char kMappedV6[] = "2001:db8::7";
const char kMappedV4[] = "192.0.2.9";
// The IPv6 address of an exit as the deposit has it, and the address the exit is observed on afterwards (all eight groups are written,
// so that the text nICEr gives back is the text written here).
const char kExitV6Old[] = "2a01:e0a:1f2:3450:1c5a:3790:e24b:8d1";
const char kExitV6New[] = "2a01:e0a:1f2:3450:77d3:12b8:90cf:4ae";

// A retransmission timeout that never runs within a test: the client makes its first transmit and then waits for the test to make the
// next ones (the registry value of nICEr's client, in ms).
constexpr uint32_t kNeverRuns = 3600 * 1000;
// A retransmission timeout so short that the client goes through its whole schedule by itself: the test waits for its end event.
constexpr uint32_t kShort = 1;

// What an answer says.
enum class Reply { MappedV6, MappedV4, MappedV6New };

const char* MappedOf(Reply aReply) {
  switch (aReply) {
    case Reply::MappedV4:
      return kMappedV4;
    case Reply::MappedV6New:
      return kExitV6New;
    case Reply::MappedV6:
      break;
  }
  return kMappedV6;
}

// A STUN server on the IPv6 loopback, in a thread of its own (the client under test runs on the socket transport service's thread and
// the test on the main thread). It counts the requests it receives and answers only the request number the test chose (aAnswerOn, 1 for
// the first; 0 never): the test decides, the server has no clock.
class StunServer {
 public:
  explicit StunServer(uint32_t aAnswerOn = 0, Reply aReply = Reply::MappedV6) : mAnswerOn(aAnswerOn), mReply(aReply) {
    mFd = PR_OpenUDPSocket(PR_AF_INET6);
    if (!mFd) {
      return;
    }
    PRNetAddr addr;
    memset(&addr, 0, sizeof(addr));
    if (PR_SetNetAddr(PR_IpAddrLoopback, PR_AF_INET6, 0, &addr) != PR_SUCCESS || PR_Bind(mFd, &addr) != PR_SUCCESS ||
        PR_GetSockName(mFd, &addr) != PR_SUCCESS) {
      PR_Close(mFd);
      mFd = nullptr;
      return;
    }
    mPort = PR_ntohs(addr.ipv6.port);
    mThread = std::thread([this] { Serve(); });
  }

  ~StunServer() {
    Stop();
    if (mFd) {
      PR_Close(mFd);
    }
  }

  explicit operator bool() const { return mFd && mPort; }
  uint16_t Port() const { return mPort; }
  std::string Entry() const { return "[::1]:" + std::to_string(mPort); }

  // How many requests the server has received so far (read from the main thread, which spins the event loop and re-reads it: the
  // server thread wakes the loop, see Wake).
  uint32_t Count() {
    std::lock_guard<std::mutex> lock(mMutex);
    return mCount;
  }

  // How many answers the server has sent: counted right after PR_SendTo of an answer returns, so that the answer is in the socket of
  // the client (the loopback queues a datagram when it is sent).
  uint32_t Answered() const { return mAnswered; }

  // Stops the server after it has read every request already in its socket (a datagram on the loopback is queued when it is sent),
  // and says how many it received in all.
  uint32_t StopAndCount() {
    Stop();
    std::lock_guard<std::mutex> lock(mMutex);
    return mCount;
  }

 private:
  void Stop() {
    mStop = true;
    if (mThread.joinable()) {
      mThread.join();
    }
  }

  // SpinEventLoopUntil sleeps in NS_ProcessNextEvent until an event of the main thread comes: a state that changed on another thread
  // (the count of requests, the count of answers) is read again only after such an event. The server thread sends an empty one after
  // every state it changes, and the main thread's condition is read after it.
  static void Wake() { (void)NS_DispatchToMainThread(NS_NewRunnableFunction("TestStealthExitStunServerWake", [] {})); }

  // Reads until told to stop (the read gives up now and then only to look at the flag), and then drains what is queued.
  void Serve() {
    uint8_t buffer[2048];
    PRNetAddr from;
    for (;;) {
      const bool stopping = mStop;
      const int32_t length = PR_RecvFrom(mFd, buffer, sizeof(buffer), 0, &from,
                                         stopping ? PR_INTERVAL_NO_WAIT : PR_MillisecondsToInterval(20));
      if (length <= 0) {
        if (stopping) {
          return;
        }
        continue;
      }
      uint32_t number;
      {
        std::lock_guard<std::mutex> lock(mMutex);
        number = ++mCount;
      }
      Wake();
      if (number == mAnswerOn) {
        Answer(buffer, length, from);
        Wake();
      }
    }
  }

  void Answer(uint8_t* aRequest, int32_t aLength, const PRNetAddr& aFrom) {
    nr_stun_message* request = nullptr;
    nr_stun_message* response = nullptr;
    nr_transport_addr mapped;
    if (!nr_stun_message_create2(&request, aRequest, aLength) && !nr_stun_decode_message(request, nullptr, nullptr) &&
        !nr_stun_message_create(&response) &&
        !nr_str_port_to_transport_addr(MappedOf(mReply), nullptr, 40000, IPPROTO_UDP, &mapped) &&
        !nr_stun_form_success_response(request, &mapped, nullptr, response) && !nr_stun_encode_message(response)) {
      (void)PR_SendTo(mFd, response->buffer, static_cast<int32_t>(response->length), 0, &aFrom, PR_INTERVAL_NO_TIMEOUT);
      ++mAnswered;
    }
    nr_stun_message_destroy(&request);
    nr_stun_message_destroy(&response);
  }

  const uint32_t mAnswerOn;
  const Reply mReply;
  PRFileDesc* mFd = nullptr;
  uint16_t mPort = 0;
  std::atomic<bool> mStop{false};
  std::mutex mMutex;
  uint32_t mCount = 0;
  std::atomic<uint32_t> mAnswered{0};
  std::thread mThread;
};

// The globals of nICEr, the loopback allowed as a peer, the deposit empty; and the retransmission timeout of nICEr's client if asked
// (its registry value: the schedule of the client is nICEr's, only its unit changes), all put back at the end.
class Observation {
 public:
  explicit Observation(uint32_t aRtoMs) : mSet(aRtoMs != 0) {
    if (!NSS_IsInitialized()) {
      NSS_NoDB_Init(nullptr);
    }
    NrIceCtx::InitializeGlobals(NrIceCtx::GlobalConfig());
    StealthExitReflexForgetAllForTests();
    StealthExitStunAllowLoopbackForTests(true);
    if (mSet) {
      NR_reg_set_uint4(const_cast<char*>(NR_STUN_REG_PREF_CLNT_RETRANSMIT_TIMEOUT), aRtoMs);
    }
  }
  ~Observation() {
    if (mSet) {
      NR_reg_del(const_cast<char*>(NR_STUN_REG_PREF_CLNT_RETRANSMIT_TIMEOUT));
    }
    StealthExitStunAllowLoopbackForTests(false);
    StealthExitReflexForgetAllForTests();
  }

 private:
  const bool mSet;
};

// What the transmits of nICEr's client are in all: its registry value.
uint32_t MaximumTransmits() {
  UINT4 transmits = 0;
  EXPECT_EQ(0, NR_reg_get_uint4(const_cast<char*>(NR_STUN_REG_PREF_CLNT_MAXIMUM_TRANSMITS), &transmits));
  return transmits;
}

// Everything the engine has put in motion has run: the socket transport service has done what was queued for it, and the main thread
// has run what that dispatched (the answer, the promise, what waits for it), by the order of the queues.
void Drain() {
  nsCOMPtr<nsIEventTarget> sts = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID);
  ASSERT_TRUE(sts);
  SyncRunnable::DispatchToThread(sts, NS_NewRunnableFunction("TestStealthExitStunDrain", [] {}));
  for (int hop = 0; hop < 4; ++hop) {
    bool ran = false;
    (void)NS_DispatchToMainThread(NS_NewRunnableFunction("TestStealthExitStunDrain", [&ran] { ran = true; }));
    ASSERT_TRUE(SpinEventLoopUntil("TestStealthExitStunDrain"_ns, [&] { return ran; }));
  }
}

bool Reflex(const nsACString& aKey, std::string* aIp) {
  nr_transport_addr addr;
  if (!StealthExitReflexGet(aKey, &addr)) {
    return false;
  }
  char ip[64];
  EXPECT_EQ(0, nr_transport_addr_get_addrstring(&addr, ip, sizeof(ip)));
  *aIp = ip;
  return true;
}

// The key of a relay that is not the one observed: any string that is not the empty key of the direct road.
const char kOtherExit[] = "socks5:7:gw.test|0:|0:|1080";

// One command: the promise the parent gives it, asked as the parent asks (StealthExitObserveVia over the observation in this process),
// with a guard the test holds and does not fire. It records what the engine said, and ends the binding it started.
class ExitCommand {
 public:
  explicit ExitCommand(const std::string& aList) {
    StealthExitPlan plan;
    plan.mRoad = StealthExitRoad::Direct;
    const nsCString servers(aList.c_str());
    mPromise = StealthExitObserveVia(
        plan, servers,
        [this, plan, servers](std::function<void(bool)>&& aAnswer) {
          mAsked = true;
          StealthExitObserveHere(plan, servers, std::move(aAnswer), [this] { mEnded = true; });
        },
        [this](std::function<void()>&& aFire) { mFire = std::move(aFire); });
    mPromise->Then(
        GetMainThreadSerialEventTarget(), __func__,
        [this](bool aObserved) {
          mSettled = true;
          mValue = aObserved;
        },
        [this](nsresult) { mSettled = true; });
  }

  ~ExitCommand() {
    if (mAsked) {
      StealthExitStunEndAllForTests();
      WaitEnded();
    }
    Drain();
  }

  bool Settled() const { return mSettled; }
  bool Value() const { return mValue; }
  bool Ended() const { return mEnded; }

  void WaitSettled() { EXPECT_TRUE(SpinEventLoopUntil("TestStealthExitStunSettled"_ns, [&] { return mSettled; })); }
  void WaitEnded() { EXPECT_TRUE(SpinEventLoopUntil("TestStealthExitStunEnded"_ns, [&] { return mEnded; })); }

 private:
  RefPtr<GenericPromise> mPromise;
  std::function<void()> mFire;
  bool mAsked = false;
  bool mSettled = false;
  bool mValue = false;
  bool mEnded = false;
};

// Spins the event loop until the server has received aCount requests or the binding of the command has ended (a request the client does
// not make after its end never comes): both conditions arrive on the main thread, the first by the wake of the server thread, the second
// by the end callback of the command. Says whether the server has received aCount requests.
bool ServerReceived(StunServer& aServer, uint32_t aCount, const ExitCommand& aCommand) {
  (void)SpinEventLoopUntil("TestStealthExitStunRequests"_ns, [&] { return aServer.Count() >= aCount || aCommand.Ended(); });
  return aServer.Count() >= aCount;
}

// The transmit of nICEr's client that ends the wait of the command: its fifth toward one server (StealthExitStun.cpp:126,
// kTransmitThatEndsTheCommandWait).
constexpr uint32_t kTransmitThatEndsTheCommandWait = 5;

// A pref put back as it was.
struct PrefSaved {
  const char* mName;
  nsCString mOld;
  bool mHad;
  explicit PrefSaved(const char* aName) : mName(aName), mHad(NS_SUCCEEDED(Preferences::GetCString(aName, mOld))) {}
  ~PrefSaved() {
    if (mHad) {
      Preferences::SetCString(mName, mOld);
    } else {
      Preferences::ClearUser(mName);
    }
  }
};

// The browser context of a PeerConnection with no proxy of its own (the default one, id 0) has IPv6 on its exit: its entry in
// network.trr.stealth.roads has the token v6:<address> (netwerk/base/StealthExitFamily.h), whatever the launch says, and that
// address is the IPv6 host address of its PeerConnections.
class ContextWithIPv6 {
 public:
  explicit ContextWithIPv6(const char* aAddress) {
    nsAutoCString roads("0=socks5,name,address,port80,v4,v6:");
    roads.Append(aAddress);
    EXPECT_EQ(NS_OK, Preferences::SetCString("network.trr.stealth.roads", roads));
  }

 private:
  PrefSaved mRoads{"network.trr.stealth.roads"};
};

// ICE TCP candidates are off (nICEr's registry value) and put back: the test is about the UDP binding.
class IceTcpOff {
 public:
  IceTcpOff() {
    mHad = NR_reg_get_char(NR_ICE_REG_ICE_TCP_DISABLE, &mWas) == 0;
    NR_reg_set_char(NR_ICE_REG_ICE_TCP_DISABLE, 1);
  }
  ~IceTcpOff() {
    if (mHad) {
      NR_reg_set_char(NR_ICE_REG_ICE_TCP_DISABLE, mWas);
    } else {
      NR_reg_del(NR_ICE_REG_ICE_TCP_DISABLE);
    }
  }

 private:
  bool mHad = false;
  char mWas = 0;
};

// The globals of nICEr, the deposit empty at the start and at the end.
struct FreshDeposit {
  FreshDeposit() {
    if (!NSS_IsInitialized()) {
      NSS_NoDB_Init(nullptr);
    }
    NrIceCtx::InitializeGlobals(NrIceCtx::GlobalConfig());
    StealthExitReflexForgetAllForTests();
  }
  ~FreshDeposit() { StealthExitReflexForgetAllForTests(); }
};

std::string IpOf(const nr_transport_addr& aAddr) {
  char ip[64];
  EXPECT_EQ(0, nr_transport_addr_get_addrstring(&aAddr, ip, sizeof(ip)));
  return ip;
}

// One PeerConnection's ICE context, made as the browser makes it (NrIceCtx::Create), with the loopback allowed as a peer (as ICE has it
// for a STUN server on the loopback: NrIceCtx::SetIceConfig). Its machine is declared (the local addresses are those of
// nr_ice_set_local_addresses, the function the guard of the host IPv6 address is the first statement of), and its gathering is a real
// one: nICEr makes the sockets, sends the binding request to the STUN server, and runs its own callback at the end of the binding.
// What is done to the context runs on the socket transport service's thread, as the PeerConnection does it; the end of the gathering is
// an event of the stream, moved to the main thread, which waits for it with the event loop.
class Collection : public sigslot::has_slots<> {
 public:
  explicit Collection(const char* aName) {
    mSts = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID);
    mCtx = NrIceCtx::Create(aName);
    if (mCtx) {
      NrIceCtx::Config config;
      config.mAllowLoopback = true;
      EXPECT_EQ(NS_OK, mCtx->SetIceConfig(config));
    }
  }

  ~Collection() {
    if (mCtx && mSts) {
      (void)SyncRunnable::DispatchToThread(mSts, NS_NewRunnableFunction("TestStealthExitCollectionClose", [this] {
        mStream = nullptr;
        mCtx->Destroy();
      }));
    }
  }

  explicit operator bool() const { return mCtx && mSts; }

  // The machine the context gathers on: the status of nr_ice_set_local_addresses for the declaration aDecl, parsed as the parent does.
  int Declare(const char* aDecl) {
    nr_local_addr declared[4];
    memset(declared, 0, sizeof(declared));
    int count = 0;
    EXPECT_EQ(0, nr_stealth_parse_network(aDecl, declared, 4, &count));
    return nr_ice_set_local_addresses(mCtx->ctx(), declared, count);
  }

  // The IPv6 host addresses of the local addresses the context has now.
  std::vector<std::string> HostV6() const {
    std::vector<std::string> out;
    const nr_ice_ctx* ctx = mCtx->ctx();
    for (int i = 0; i < ctx->local_addr_ct; ++i) {
      if (ctx->local_addrs[i].addr.ip_version == NR_IPV6) {
        out.push_back(IpOf(ctx->local_addrs[i].addr));
      }
    }
    return out;
  }

  // The gathering of one stream with one component, with the STUN server at aServerPort on the IPv6 loopback, up to its end.
  bool Gather(uint16_t aServerPort) {
    nsTArray<NrIceCtx::ParsedIceServer> servers;
    NrIceCtx::ParsedIceServer server;
    server.mUri.mScheme = IceServerParser::StunTurnScheme::Stun;
    server.mUri.mHost = "::1"_ns;
    server.mUri.mPort = aServerPort;
    server.mUri.mTransport = IceServerParser::IceTransport::Udp;
    servers.AppendElement(server);
    // The servers are copied into a stream when it is made: they come first.
    if (NS_FAILED(mCtx->SetIceServers(servers, false))) {
      ADD_FAILURE() << "the STUN server was refused by the context";
      return false;
    }
    nsresult started = NS_ERROR_FAILURE;
    (void)SyncRunnable::DispatchToThread(mSts, NS_NewRunnableFunction("TestStealthExitCollectionStart", [&] {
      mStream = mCtx->CreateStream("stealth-exit-collection", "stealth-exit-collection", 1);
      if (!mStream || NS_FAILED(mStream->SetIceCredentials("stealthufrag", "stealth-password-of-more-than-22-chars"))) {
        return;
      }
      mStream->SignalGatheringStateChange.connect(this, &Collection::OnGatheringState);
      started = mCtx->StartGathering(false, false);
    }));
    if (NS_FAILED(started)) {
      ADD_FAILURE() << "the gathering did not start";
      return false;
    }
    return SpinEventLoopUntil("TestStealthExitCollectionGathered"_ns, [&] { return *mGathered; });
  }

  // Whether the stream has a server reflexive candidate with the address aIp: the candidate nICEr's callback made of the mapped address.
  bool HasServerReflexive(const std::string& aIp) {
    bool found = false;
    (void)SyncRunnable::DispatchToThread(mSts, NS_NewRunnableFunction("TestStealthExitCollectionCandidates", [&] {
      std::vector<NrIceCandidate> candidates;
      if (mStream && NS_SUCCEEDED(mStream->GetLocalCandidates(&candidates))) {
        for (const NrIceCandidate& candidate : candidates) {
          found = found || (candidate.type == NrIceCandidate::ICE_SERVER_REFLEXIVE && candidate.cand_addr.host == aIp);
        }
      }
    }));
    return found;
  }

 private:
  void OnGatheringState(const std::string&, NrIceMediaStream::GatheringState aState) {
    if (aState == NrIceMediaStream::ICE_STREAM_GATHER_COMPLETE) {
      std::shared_ptr<bool> gathered = mGathered;
      (void)NS_DispatchToMainThread(NS_NewRunnableFunction("TestStealthExitCollectionEnd", [gathered] { *gathered = true; }));
    }
  }

  nsCOMPtr<nsIEventTarget> mSts;
  RefPtr<NrIceCtx> mCtx;
  RefPtr<NrIceMediaStream> mStream;
  std::shared_ptr<bool> mGathered = std::make_shared<bool>(false);  // written and read on the main thread only
};

}  // namespace

TEST(StealthDeclaredNetwork, TheCommandAnswersFalseAtTheFifthTransmitOfTheClientAndNotBefore)
{
  Observation observation(kNeverRuns);
  StunServer server;  // never answers
  ASSERT_TRUE(server);
  ExitCommand command(server.Entry());
  ASSERT_TRUE(ServerReceived(server, 1, command)) << "the server received " << server.Count() << " of " << 1
                                                  << " requests and the binding had ended";
  Drain();
  EXPECT_FALSE(command.Settled()) << "the command answered after the first transmit";
  // The transmits of nICEr's client, one at a time: the command has not answered after any of the first four.
  for (uint32_t made = 2; made < kTransmitThatEndsTheCommandWait; ++made) {
    StealthExitStunForceTransmitForTests();
    ASSERT_TRUE(ServerReceived(server, made, command)) << "the server received " << server.Count() << " of " << made
                                                       << " requests and the binding had ended";
    Drain();
    EXPECT_FALSE(command.Settled()) << "the command answered after transmit " << made << " of the client";
  }
  // The fifth ends the wait of the command: false, and no address.
  StealthExitStunForceTransmitForTests();
  ASSERT_TRUE(ServerReceived(server, kTransmitThatEndsTheCommandWait, command))
      << "the server received " << server.Count() << " of " << kTransmitThatEndsTheCommandWait
      << " requests and the binding had ended";
  Drain();
  ASSERT_TRUE(command.Settled()) << "the command had not answered after the fifth transmit of the client";
  EXPECT_FALSE(command.Value());
  std::string ip;
  EXPECT_FALSE(Reflex(StealthExitKeyDirect(), &ip));
}

TEST(StealthDeclaredNetwork, AnAnswerThatComesAfterTheFifthTransmitIsKeptInTheDepositAllTheSame)
{
  Observation observation(kNeverRuns);
  StunServer server(6);  // answers the sixth request
  ASSERT_TRUE(server);
  ExitCommand command(server.Entry());
  ASSERT_TRUE(ServerReceived(server, 1, command)) << "the server received " << server.Count() << " of " << 1
                                                  << " requests and the binding had ended";
  std::string ip;
  for (uint32_t made = 2; made <= kTransmitThatEndsTheCommandWait; ++made) {
    StealthExitStunForceTransmitForTests();
    ASSERT_TRUE(ServerReceived(server, made, command)) << "the server received " << server.Count() << " of " << made
                                                       << " requests and the binding had ended";
  }
  Drain();
  ASSERT_TRUE(command.Settled());
  EXPECT_FALSE(command.Value()) << "the answer was not there at the fifth transmit";
  EXPECT_FALSE(Reflex(StealthExitKeyDirect(), &ip)) << "no deposit yet: the server has not answered";
  // The sixth transmit, the answer, and the end of the binding: the deposit is written after the command answered.
  StealthExitStunForceTransmitForTests();
  command.WaitEnded();
  ASSERT_TRUE(Reflex(StealthExitKeyDirect(), &ip)) << "the binding stopped at the answer of the command and lost the late address";
  EXPECT_EQ(kMappedV6, ip);
  EXPECT_FALSE(command.Value()) << "the command had answered, and says so once";
  EXPECT_FALSE(Reflex(nsDependentCString(kOtherExit), &ip)) << "kept for the exit it was asked on, and no other";
}

TEST(StealthDeclaredNetwork, AnAnswerToTheFirstRequestIsInTimeAndTheCommandAnswersTrue)
{
  Observation observation(kNeverRuns);
  StunServer server(1);
  ASSERT_TRUE(server);
  ExitCommand command(server.Entry());
  command.WaitSettled();
  EXPECT_TRUE(command.Value());
  command.WaitEnded();
  std::string ip;
  ASSERT_TRUE(Reflex(StealthExitKeyDirect(), &ip));
  EXPECT_EQ(kMappedV6, ip);
  EXPECT_FALSE(Reflex(nsDependentCString(kOtherExit), &ip)) << "the exit of a relay has observed nothing";
  EXPECT_EQ(1u, server.StopAndCount()) << "the answer ended the client: no second request";
}

TEST(StealthDeclaredNetwork, ASilentServerGetsExactlyTheTransmitsOfTheClientAndGivesNoDeposit)
{
  Observation observation(kShort);  // the client goes through its whole schedule by itself
  StunServer first;
  StunServer second;
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  ExitCommand command(first.Entry() + "," + second.Entry());
  command.WaitEnded();
  command.WaitSettled();
  EXPECT_FALSE(command.Value());
  std::string ip;
  EXPECT_FALSE(Reflex(StealthExitKeyDirect(), &ip));
  // Every server was asked as many times as the client transmits, and no server was asked for another's turn.
  const uint32_t transmits = MaximumTransmits();
  EXPECT_EQ(transmits, first.StopAndCount());
  EXPECT_EQ(transmits, second.StopAndCount());
}

TEST(StealthDeclaredNetwork, EveryServerIsAskedFromTheStartAndOneAnswerIsEnoughWhateverItsPlace)
{
  for (const bool answeringFirst : {true, false}) {
    Observation observation(kNeverRuns);
    StunServer answering(1);
    StunServer silent;
    ASSERT_TRUE(answering);
    ASSERT_TRUE(silent);
    const std::string list = answeringFirst ? answering.Entry() + "," + silent.Entry() : silent.Entry() + "," + answering.Entry();
    ExitCommand command(list);
    // Until the command settled or the answering server has sent its answer: the first by the promise's main-thread hop, the second by
    // the wake of the server thread.
    ASSERT_TRUE(SpinEventLoopUntil("TestStealthExitStunSettledOrAnswered"_ns,
                                   [&] { return command.Settled() || answering.Answered() >= 1; }))
        << "the command had not settled and the answering server had not answered";
    // The fence: the answer is in the client's socket when PR_SendTo returns (loopback), and two synchronous round trips to the socket
    // transport service have a DoPollIteration between them (netwerk/base/nsSocketTransportService2.cpp:1233-1282,
    // MarkTheLastElementOfPendingQueue), so the answer has been read; each Drain then runs the main-thread hops of what it did.
    Drain();
    Drain();
    // Only if the answer was read and did not settle the command (a broken product): the silent server's client is forced up to its fifth
    // transmit, the end of the wait the command has (StealthExitStun.cpp:121-126), so that the command ends by its own rule. Never before
    // the fence: on a correct product a forced transmit before the answer is read sends a second request to the silent server.
    for (uint32_t made = silent.Count() + 1; !command.Settled() && made <= kTransmitThatEndsTheCommandWait; ++made) {
      StealthExitStunForceTransmitForTests();
      ASSERT_TRUE(ServerReceived(silent, made, command)) << "the server received " << silent.Count() << " of " << made
                                                         << " requests and the binding had ended";
      Drain();
    }
    ASSERT_TRUE(command.Settled()) << "the command had not answered after the fifth transmit of the silent server's client";
    EXPECT_TRUE(command.Value()) << (answeringFirst ? "answering server first" : "silent server first");
    command.WaitEnded();
    std::string ip;
    ASSERT_TRUE(Reflex(StealthExitKeyDirect(), &ip));
    EXPECT_EQ(kMappedV6, ip);
    // The silent server was asked too, at the start, by its own client: it did not wait for the other.
    EXPECT_EQ(1u, silent.StopAndCount());
    EXPECT_EQ(1u, answering.StopAndCount());
  }
}

TEST(StealthDeclaredNetwork, AnAnswerThatIsNotIPv6IsNotAnObservationOfTheIPv6AddressOfTheExit)
{
  Observation observation(kNeverRuns);
  StunServer server(1, Reply::MappedV4);
  ASSERT_TRUE(server);
  ExitCommand command(server.Entry());
  command.WaitSettled();
  EXPECT_FALSE(command.Value());
  command.WaitEnded();
  std::string ip;
  EXPECT_FALSE(Reflex(StealthExitKeyDirect(), &ip));
  // Control: the same server answering with an IPv6 address is an observation (the test of the first request).
}

// The hook of the srflx candidate (ice_candidate.cpp, nr_ice_srvrflx_stun_finished_cb), through the callback of nICEr itself: a real
// gathering of a PeerConnection on a declared machine with IPv6, a STUN server on the IPv6 loopback that answers an IPv6 address that is
// not the one the road of the context carries (as an exit whose address changed would). Without the wrap the mapped address is copied into
// the candidate and nothing is kept: the deposit stays empty. The host IPv6 address of the gathering, and of the next one, is the road's
// (StealthContextIPv6Of): what the binding observed is kept for the exit and is no host address.
TEST(StealthDeclaredNetwork, TheIPv6AddressTheBindingOfARealGatheringAnsweredIsKeptForTheExitAndTheHostAddressStaysTheRoads)
{
  FreshDeposit fresh;
  ContextWithIPv6 context(kExitV6Old);
  IceTcpOff tcpOff;
  StunServer server(1, Reply::MappedV6New);
  ASSERT_TRUE(server);

  std::string ip;
  ASSERT_FALSE(Reflex(StealthExitKeyDirect(), &ip)) << "the exit was observed before its binding was asked";

  {
    Collection first("stealth-exit-real-gathering");
    ASSERT_TRUE(first);
    // The base of the srflx candidate: the host IPv6 address of the road of the context (StealthExitReflex.cpp), with nothing observed yet.
    ASSERT_EQ(0, first.Declare("v4=192.168.1.23;v6=1"));
    ASSERT_EQ(std::vector<std::string>{kExitV6Old}, first.HostV6()) << "no IPv6 base for the STUN server";
    ASSERT_TRUE(first.Gather(server.Port()));
    // nICEr's callback of the end of the binding ran: the candidate is the mapped address, which the hook gives back as it took it.
    ASSERT_TRUE(first.HasServerReflexive(kExitV6New)) << "no srflx candidate with the address the server answered";
    // (a) And the address the exit was observed on is the deposit's.
    ASSERT_TRUE(Reflex(StealthExitKeyDirect(), &ip));
    EXPECT_EQ(kExitV6New, ip) << "the srflx callback of nICEr did not keep the IPv6 address its server answered for the exit";
  }

  // (b) The gathering that follows, on the same exit: its host IPv6 address is the one the road carries, not the one observed last.
  Collection next("stealth-exit-next-gathering");
  ASSERT_TRUE(next);
  ASSERT_EQ(0, next.Declare("v4=192.168.1.23;v6=1"));
  EXPECT_EQ(std::vector<std::string>{kExitV6Old}, next.HostV6()) << "the next gathering took the address observed last as its host address";
}

TEST(StealthDeclaredNetwork, ALoopbackServerIsRefusedAsItIsForICEAndNothingIsSentOrObserved)
{
  // Control of the test seam: without it the peer is refused by nICEr's own check, nothing is sent, nothing is kept.
  Observation observation(kNeverRuns);
  StealthExitStunAllowLoopbackForTests(false);
  StunServer server(1);
  ASSERT_TRUE(server);
  ExitCommand command(server.Entry());
  command.WaitSettled();
  EXPECT_FALSE(command.Value());
  command.WaitEnded();
  std::string ip;
  EXPECT_FALSE(Reflex(StealthExitKeyDirect(), &ip));
  EXPECT_EQ(0u, server.StopAndCount());
}

TEST(StealthDeclaredNetwork, TheLimitIsNicersScheduleFromItsRegistryValuesAndItsDefaultsWithoutThem)
{
  // 100, 200, 400, 800, 1600, 3200 and a last wait of 3200 + 16 * 100: the schedule of nICEr's client with its own defaults, as a
  // table of the formula; no time passes.
  NrIceCtx::InitializeGlobals(NrIceCtx::GlobalConfig());
  EXPECT_EQ(11100u, StealthExitStunLimitMs());
  {
    Observation scaled(10);  // 10, 20, 40, 80, 160, 320, 320 + 160
    EXPECT_EQ(1110u, StealthExitStunLimitMs());
  }
  EXPECT_EQ(11100u, StealthExitStunLimitMs()) << "back to the defaults when the registry value is gone";
}

TEST(StealthDeclaredNetwork, WhenTheProcessThatObservesNeverAnswersTheGuardEndsTheWaitWithFalseAndALateAnswerBreaksNothing)
{
  StealthExitPlan plan;
  plan.mRoad = StealthExitRoad::Direct;
  const nsCString servers = "[2001:db8::1]:3478"_ns;
  const auto settle = [](const RefPtr<GenericPromise>& aPromise, bool* aSettled, bool* aValue) {
    aPromise->Then(
        GetMainThreadSerialEventTarget(), __func__,
        [aSettled, aValue](bool aObserved) {
          *aSettled = true;
          *aValue = aObserved;
        },
        [aSettled](nsresult) { *aSettled = true; });
  };

  {
    // The request is made and its answer never comes (a socket process that does not start or dies, a reply that is lost).
    std::function<void(bool)> lostAnswer;
    std::function<void()> fire;
    bool settled = false;
    bool value = true;
    settle(StealthExitObserveVia(
               plan, servers, [&](std::function<void(bool)>&& aAnswer) { lostAnswer = std::move(aAnswer); },
               [&](std::function<void()>&& aFire) { fire = std::move(aFire); }),
           &settled, &value);
    ASSERT_TRUE(lostAnswer);
    ASSERT_TRUE(fire) << "the guard was not armed";
    Drain();
    EXPECT_FALSE(settled) << "the wait ended with nobody's word";
    fire();  // the guard
    ASSERT_TRUE(SpinEventLoopUntil("TestStealthExitStunGuard"_ns, [&] { return settled; }));
    EXPECT_FALSE(value);
    lostAnswer(true);  // the answer comes after the guard: nothing changes, nothing breaks
    Drain();
    EXPECT_FALSE(value);
  }
  {
    // Control: the answer comes, the promise says it, and the guard that fires after it changes nothing.
    std::function<void()> fire;
    bool settled = false;
    bool value = false;
    settle(StealthExitObserveVia(
               plan, servers, [](std::function<void(bool)>&& aAnswer) { aAnswer(true); },
               [&](std::function<void()>&& aFire) { fire = std::move(aFire); }),
           &settled, &value);
    ASSERT_TRUE(SpinEventLoopUntil("TestStealthExitStunGuard"_ns, [&] { return settled; }));
    EXPECT_TRUE(value);
    ASSERT_TRUE(fire);
    fire();
    Drain();
    EXPECT_TRUE(value) << "the guard, late, took the answer back";
  }
  {
    // Control: no road, or no IPv6 server in the list: settled false at once, nobody is asked, no guard is armed.
    StealthExitPlan none;
    bool asked = false;
    bool armed = false;
    for (const auto& [thePlan, theServers] : {std::pair<StealthExitPlan, nsCString>{none, servers},
                                              std::pair<StealthExitPlan, nsCString>{plan, "192.0.2.1:3478"_ns},
                                              std::pair<StealthExitPlan, nsCString>{plan, ""_ns}}) {
      bool settled = false;
      bool value = true;
      settle(StealthExitObserveVia(
                 thePlan, theServers, [&](std::function<void(bool)>&&) { asked = true; },
                 [&](std::function<void()>&&) { armed = true; }),
             &settled, &value);
      ASSERT_TRUE(SpinEventLoopUntil("TestStealthExitStunGuard"_ns, [&] { return settled; }));
      EXPECT_FALSE(value);
    }
    EXPECT_FALSE(asked);
    EXPECT_FALSE(armed);
  }
}

}  // namespace mozilla
