/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): see StealthExitStun.h. This unit holds the binding itself (nICEr's headers:
 * they do not mix with IPDL's, so what sends the request to the socket process is StealthExitStunIpc.cpp). */

#include "StealthExitStun.h"

#include <limits.h>
#include <string.h>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "StealthExitReflex.h"
#include "StealthPcUdpProxy.h"
#include "mozilla/RefPtr.h"
#include "mozilla/SyncRunnable.h"
#include "mozilla/StaticPrefs_stealthfox.h"
#include "nsCOMPtr.h"
#include "nsIEventTarget.h"
#include "nsIProxyInfo.h"
#include "nsISocketTransportService.h"
#include "nsNetCID.h"
#include "nsSOCKSUDPIOLayer.h"
#include "nsServiceManagerUtils.h"
#include "nsThreadUtils.h"
#include "prio.h"
#include "prnetdb.h"

// nICEr is C++: its headers are not wrapped in extern "C". After Mozilla's headers: csi_platform.h defines strlcpy and the
// log levels as macros (nr_socket_prsock.cpp keeps them away from Mozilla's includes), as StealthExitReflex.cpp does.
// The config header first: the definitions nICEr is built with.
// clang-format off
#include "nr_stealth_nicer_config.h"
#include <csi_platform.h>
#include "nr_api.h"
#include "registry.h"
#include "transport_addr.h"
#include "nr_socket.h"
#include "ice_ctx.h"
#include "stun_client_ctx.h"
#include "stun_reg.h"
// clang-format on

#include "nr_socket_prsock.h"
#include "nricectx.h"

namespace mozilla {

namespace {

std::atomic<bool> sAllowLoopbackForTests{false};

// The filters nICEr's STUN client puts on the address of its peer and on the address it is told it has: the ones ICE gives its own
// clients (nr_ice_srvrflx_start_stun), whose NR_ICE_CTX_FLAGS_ALLOW_LOOPBACK and ..._ALLOW_LINK_LOCAL a browser never sets.
int AddressChecks() {
  int checks = NR_STUN_TRANSPORT_ADDR_CHECK_WILDCARD;
  if (!sAllowLoopbackForTests) {
    checks |= NR_STUN_TRANSPORT_ADDR_CHECK_LOOPBACK | NR_STUN_TRANSPORT_ADDR_CHECK_LINK_LOCAL;
  }
  return checks;
}

std::string Trimmed(const std::string& aText) {
  const char* kSpace = " \t\r\n";
  const size_t first = aText.find_first_not_of(kSpace);
  if (first == std::string::npos) {
    return std::string();
  }
  return aText.substr(first, aText.find_last_not_of(kSpace) - first + 1);
}

// "[ipv6]:port"; false for anything else. The literal is NSPR's (the parser of the browser's own socket code), the port is decimal
// digits and nothing else, from 1 to 65535. The unspecified address is no server.
bool ParseEntry(const std::string& aEntry, StealthExitStunServer* aServer) {
  if (aEntry.size() < 6 || aEntry[0] != '[') {
    return false;
  }
  const size_t close = aEntry.find(']');
  if (close == std::string::npos || close < 2) {
    return false;
  }
  const std::string port = aEntry.substr(close + 1);
  if (port.size() < 2 || port.size() > 6 || port[0] != ':') {
    return false;
  }
  uint32_t value = 0;
  for (size_t i = 1; i < port.size(); ++i) {
    if (port[i] < '0' || port[i] > '9') {
      return false;
    }
    value = value * 10 + static_cast<uint32_t>(port[i] - '0');
  }
  if (value < 1 || value > 65535) {
    return false;
  }
  const std::string ip = aEntry.substr(1, close - 1);
  PRNetAddr addr;
  memset(&addr, 0, sizeof(addr));
  if (PR_StringToNetAddr(ip.c_str(), &addr) != PR_SUCCESS || addr.raw.family != PR_AF_INET6 ||
      PR_IsNetAddrType(&addr, PR_IpAddrAny)) {
    return false;
  }
  aServer->mIp.Assign(ip.c_str(), ip.size());
  aServer->mPort = static_cast<uint16_t>(value);
  return true;
}

// The datagram socket of one binding: a socket of ICE (NrSocket: the poll of the socket transport service, the filters of its send,
// its receive), made as the PeerConnections' sockets are made (nr_socket_prsock.cpp, NrSocket::create): the SOCKS5 UDP layer pushed
// before the bind when the exit is a relay, the road taken after it. Only its birth differs: the IPv6 wildcard on port 0, and no
// proxy config (the proxy is the one of the exit, not the one of a document).
class StealthExitStunSocket final : public NrSocket {
 public:
  explicit StealthExitStunSocket(RefPtr<net::PcUdpProxy> aProxy) : mProxy(std::move(aProxy)) {}

  // The command that decided the exit waits for the first four waits of nICEr's client, and that wait ends when the client makes its
  // fifth transmit toward any one server (stun_client_ctx.cpp:365-388, request_ct): the end of the wait is the transmit, an event of
  // the client that follows its own schedule (the registry's values, the retransmissions forced by a test), not a time computed
  // here. The sends of this socket are those of the clients: aThen is called, once, with the fifth send to one server.
  static constexpr uint32_t kTransmitThatEndsTheCommandWait = 5;
  void WhenTheFifthTransmitIsMade(std::function<void()>&& aThen) { mOnFifth = std::move(aThen); }

  int sendto(const void* aMsg, size_t aLen, int aFlags, const nr_transport_addr* aTo) override {
    const int r = NrSocket::sendto(aMsg, aLen, aFlags, aTo);
    uint32_t* count = nullptr;
    for (auto& sent : mSent) {
      if (!nr_transport_addr_cmp(&sent.first, aTo, NR_TRANSPORT_ADDR_CMP_MODE_ALL)) {
        count = &sent.second;
      }
    }
    if (!count) {
      mSent.emplace_back(*aTo, 0);
      count = &mSent.back().second;
    }
    if (++*count == kTransmitThatEndsTheCommandWait && mOnFifth) {
      mOnFifth();
    }
    return r;
  }

  int create(nr_transport_addr* aAddr) override {
    (void)aAddr;  // always the IPv6 wildcard: no address of the host is looked at
    nsresult rv;
    nsCOMPtr<nsISocketTransportService> stservice = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID, &rv);
    if (NS_FAILED(rv) || !stservice) {
      return R_INTERNAL;
    }
    PRNetAddr naddr;
    memset(&naddr, 0, sizeof(naddr));
    if (PR_SetNetAddr(PR_IpAddrAny, PR_AF_INET6, 0, &naddr) != PR_SUCCESS) {
      return R_INTERNAL;
    }
    if (!(fd_ = PR_OpenUDPSocket(PR_AF_INET6))) {
      return R_INTERNAL;  // a host with no IPv6 stack: nothing is observed
    }
    if (mProxy && NS_FAILED(net::nsSOCKSUDPIOLayerPushOnUnbornSocket(fd_, mProxy))) {
      return R_INTERNAL;
    }
    if (PR_Bind(fd_, &naddr) != PR_SUCCESS) {
      return R_INTERNAL;
    }
    net::nsSOCKSUDPIOLayerSocketBorn(fd_);
    PRNetAddr bound;
    if (PR_GetSockName(fd_, &bound) != PR_SUCCESS ||
        nr_str_port_to_transport_addr("::", nullptr, PR_ntohs(bound.ipv6.port), IPPROTO_UDP, &my_addr_)) {
      return R_INTERNAL;
    }
    PRSocketOptionData nonblocking;
    nonblocking.option = PR_SockOpt_Nonblocking;
    nonblocking.value.non_blocking = PR_TRUE;
    if (PR_SetSocketOption(fd_, &nonblocking) != PR_SUCCESS) {
      return R_INTERNAL;
    }
    ststhread_ = do_QueryInterface(stservice, &rv);
    if (NS_FAILED(rv) || NS_FAILED(stservice->AttachSocket(fd_, this))) {
      return R_INTERNAL;
    }
    return 0;
  }

 private:
  ~StealthExitStunSocket() = default;

  RefPtr<net::PcUdpProxy> mProxy;  // null: the direct road
  std::vector<std::pair<nr_transport_addr, uint32_t>> mSent;  // transmits made to each server
  std::function<void()> mOnFifth;
};

// One observation of one exit, on the socket transport service's thread: one socket, and nICEr's STUN client toward every server at
// once (one client each, all on that socket). The first answer that gives an IPv6 address wins and is kept in the deposit under the key
// of the exit; the others are dropped. It ends when every client has ended, so the worst case is one limit of nICEr's client
// (StealthExitStunLimitMs), not one per server.
//
// It answers once (aDone, on the main thread) and goes on: true as soon as an address is observed, false when the first client makes its
// fifth transmit with none (the command that waits for the answer stops waiting there) or when every client has ended with none. An
// answer that comes after the false is kept in the deposit all the same: the binding ends at its own limit, never at the answer.
class StealthExitStunBinding final {
 public:
  NS_INLINE_DECL_THREADSAFE_REFCOUNTING(StealthExitStunBinding)

  StealthExitStunBinding(nsCString aKey, RefPtr<net::PcUdpProxy> aProxy, nsTArray<StealthExitStunServer>&& aServers,
                         std::function<void(bool)>&& aDone, std::function<void()>&& aEnded)
      : mKey(std::move(aKey)),
        mProxy(std::move(aProxy)),
        mServers(std::move(aServers)),
        mDone(std::move(aDone)),
        mEnded(std::move(aEnded)) {}

  // On the socket transport service's thread, after the ICE globals of the process were made (StealthExitStunWhenIceIsReady).
  void Begin() {
    mSelf = this;  // until Finish: the socket and the clients call back with a plain pointer
    Live().push_back(this);
    if (!NR_reg_initted()) {
      // The globals were not made (the transport handler that makes them did not get to run): nICEr's client has no crypto without
      // them, and calling it would end the process. No observation.
      Finish(false);
      return;
    }
    RefPtr<StealthExitStunSocket> socket = new StealthExitStunSocket(mProxy);
    nr_transport_addr wildcard;
    if (nr_str_port_to_transport_addr("::", nullptr, 0, IPPROTO_UDP, &wildcard) || socket->create(&wildcard)) {
      Finish(false);
      return;
    }
    socket->WhenTheFifthTransmitIsMade([this] { Answer(false); });
    NrSocketBase* base = socket.get();
    if (nr_socket_create_int(static_cast<void*>(base), base->vtbl(), &mNr)) {
      base->close();
      Finish(false);
      return;
    }
    // The nr_socket owns one reference now, released by nr_socket_destroy (the same release as Mozilla's own local socket creation).
    NrSocketBase* owned = socket.forget().take();
    (void)owned;
    NR_SOCKET fd;
    if (nr_socket_getfd(mNr, &fd) || NR_ASYNC_WAIT(fd, NR_ASYNC_WAIT_READ, &StealthExitStunBinding::Readable, this)) {
      Finish(false);
      return;
    }
    for (const StealthExitStunServer& server : mServers) {
      nr_transport_addr peer;
      if (nr_str_port_to_transport_addr(server.mIp.get(), nullptr, server.mPort, IPPROTO_UDP, &peer)) {
        continue;
      }
      auto probe = std::make_unique<Probe>();
      probe->mOwner = this;
      probe->mIndex = mProbes.size();
      if (nr_stun_client_ctx_create("stealth-exit", mNr, &peer, 0, AddressChecks(), &probe->mClient)) {
        continue;
      }
      Probe* started = probe.get();
      mProbes.push_back(std::move(probe));
      if (nr_stun_client_start(started->mClient, NR_STUN_CLIENT_MODE_BINDING_REQUEST_NO_AUTH, &StealthExitStunBinding::Ended,
                               started)) {
        if (!started->mEnded) {
          nr_stun_client_ctx_destroy(&started->mClient);  // refused before it started (an address ICE does not accept)
        }
      }
    }
    NoClientLeft();
  }

  // Before Begin ran: the request to the socket transport service did not go out.
  void GiveUp() { Finish(false); }

  // Tests only, on the socket transport service's thread: every client makes its next transmit now (nr_stun_client_force_retransmit
  // cancels the wait that is pending), or the binding ends at once with no answer. A test with a retransmission timeout so long that it
  // never runs drives the transmits one by one with the first, and ends what it left with the second.
  void ForceTransmitForTests() {
    for (const auto& probe : mProbes) {
      if (probe->mClient && !probe->mEnded) {
        (void)nr_stun_client_force_retransmit(probe->mClient);
      }
    }
  }
  void EndForTests() { Finish(false); }

  // The bindings alive in this process, socket transport service's thread only (for the two functions above).
  static std::vector<StealthExitStunBinding*>& Live() {
    static std::vector<StealthExitStunBinding*> sLive;
    return sLive;
  }

 private:
  ~StealthExitStunBinding() = default;

  // One client, one server.
  struct Probe {
    StealthExitStunBinding* mOwner = nullptr;
    size_t mIndex = 0;
    nr_stun_client_ctx* mClient = nullptr;
    bool mEnded = false;
  };

  // nICEr's client is done (an answer, an error answer, the end of its retransmissions). A dispatch: a client is never destroyed
  // inside its own callback.
  static void Ended(NR_SOCKET aSock, int aHow, void* aArg) {
    Probe* probe = static_cast<Probe*>(aArg);
    RefPtr<StealthExitStunBinding> self = probe->mOwner;
    probe->mEnded = true;
    (void)NS_DispatchToCurrentThread(NewRunnableMethod<size_t>("StealthExitStunBinding::OnProbeEnded", self,
                                                               &StealthExitStunBinding::OnProbeEnded, probe->mIndex));
  }

  void OnProbeEnded(size_t aIndex) {
    if (mFinished || aIndex >= mProbes.size() || !mProbes[aIndex]->mClient) {
      return;
    }
    nr_stun_client_ctx* client = mProbes[aIndex]->mClient;
    mProbes[aIndex]->mClient = nullptr;
    bool observed = false;
    if (client->state == NR_STUN_CLIENT_STATE_DONE) {
      const nr_transport_addr& mapped = client->results.stun_binding_response.mapped_addr;
      if (mapped.ip_version == NR_IPV6) {
        StealthExitReflexSet(mKey, mapped);
        observed = true;
      }
    }
    nr_stun_client_ctx_destroy(&client);
    if (observed) {
      Finish(true);
    } else {
      NoClientLeft();
    }
  }

  // Every client has ended with no address: nothing was observed.
  void NoClientLeft() {
    for (const auto& probe : mProbes) {
      if (probe->mClient) {
        return;
      }
    }
    Finish(false);
  }

  // The socket has something to read: the same loop as nr_ice_socket_readable_cb (re-armed first, a read that finds nothing is no
  // error), the datagram offered to every client, each of which keeps it only if it is the answer to its own request.
  static void Readable(NR_SOCKET aSock, int aHow, void* aArg) {
    RefPtr<StealthExitStunBinding> self = static_cast<StealthExitStunBinding*>(aArg);
    self->OnReadable(aSock, aHow);
  }

  void OnReadable(NR_SOCKET aSock, int aHow) {
    if (mFinished || !mNr) {
      return;
    }
    UCHAR buffer[2048];
    size_t length = 0;
    nr_transport_addr from;
    const int r = nr_socket_recvfrom(mNr, buffer, sizeof(buffer), &length, 0, &from);
    NR_ASYNC_WAIT(aSock, aHow, &StealthExitStunBinding::Readable, this);
    if (r || length > static_cast<size_t>(INT_MAX)) {
      return;
    }
    for (const auto& probe : mProbes) {
      if (probe->mClient && !probe->mEnded) {
        (void)nr_stun_client_process_response(probe->mClient, buffer, static_cast<int>(length), &from);
      }
    }
  }

  // The one answer, on the main thread. Later calls do nothing: the answer is the first thing that is known.
  void Answer(bool aObserved) {
    if (mAnswered) {
      return;
    }
    mAnswered = true;
    std::function<void(bool)> done = std::move(mDone);
    (void)NS_DispatchToMainThread(
        NS_NewRunnableFunction("StealthExitStunAnswer", [done = std::move(done), aObserved] { done(aObserved); }));
  }

  void Finish(bool aObserved) {
    if (mFinished) {
      return;
    }
    mFinished = true;
    for (const auto& probe : mProbes) {
      if (probe->mClient) {
        nr_stun_client_ctx_destroy(&probe->mClient);
      }
    }
    if (mNr) {
      nr_socket_destroy(&mNr);
    }
    auto& live = Live();
    for (size_t i = 0; i < live.size(); ++i) {
      if (live[i] == this) {
        live.erase(live.begin() + i);
        break;
      }
    }
    Answer(aObserved);
    if (mEnded) {
      (void)NS_DispatchToMainThread(NS_NewRunnableFunction("StealthExitStunEnded", [ended = std::move(mEnded)] { ended(); }));
    }
    RefPtr<StealthExitStunBinding> self = std::move(mSelf);
  }

  const nsCString mKey;
  const RefPtr<net::PcUdpProxy> mProxy;
  const nsTArray<StealthExitStunServer> mServers;
  std::function<void(bool)> mDone;
  std::function<void()> mEnded;
  RefPtr<StealthExitStunBinding> mSelf;
  nr_socket* mNr = nullptr;
  std::vector<std::unique_ptr<Probe>> mProbes;
  bool mAnswered = false;
  bool mFinished = false;
};

}  // namespace

nsTArray<StealthExitStunServer> StealthExitStunServersFrom(const nsACString& aList) {
  nsTArray<StealthExitStunServer> servers;
  const std::string list(aList.BeginReading(), aList.Length());
  size_t begin = 0;
  while (begin <= list.size()) {
    size_t end = list.find(',', begin);
    if (end == std::string::npos) {
      end = list.size();
    }
    StealthExitStunServer server;
    if (ParseEntry(Trimmed(list.substr(begin, end - begin)), &server)) {
      servers.AppendElement(std::move(server));
    }
    begin = end + 1;
  }
  return servers;
}

nsCString StealthExitStunServersText() {
  nsAutoCString text;
  {
    auto declared = StaticPrefs::stealthfox_network_exit_stun_servers();
    text = *declared;
  }
  return nsCString(text);
}

nsTArray<StealthExitStunServer> StealthExitStunServers() { return StealthExitStunServersFrom(StealthExitStunServersText()); }

StealthExitPlan StealthExitPlanOf(nsIProxyInfo* aProxy, bool aHasIPv6) {
  StealthExitPlan plan;
  if (!aHasIPv6) {
    return plan;
  }
  // The rule of the PeerConnections' own UDP: no proxy is this machine's road, a SOCKS5 proxy the session measured coherent is a
  // relay, any other proxy carries no UDP (a router that drops it).
  net::PcUdpSocks5Info info;
  switch (net::PcUdpProxy::KindFor(NS_OK, aProxy, &info)) {
    case net::PcUdpProxy::Kind::Direct:
      plan.mRoad = StealthExitRoad::Direct;
      break;
    case net::PcUdpProxy::Kind::Socks5:
      plan.mRoad = StealthExitRoad::Relay;
      plan.mHost = info.mHost;
      plan.mPort = info.mPort;
      plan.mUser = info.mUser;
      plan.mPass = info.mPass;
      break;
    case net::PcUdpProxy::Kind::Resolving:
    case net::PcUdpProxy::Kind::Blocked:
      break;
  }
  return plan;
}

bool StealthExitKeyOfPlan(const StealthExitPlan& aPlan, nsCString* aKey) {
  switch (aPlan.mRoad) {
    case StealthExitRoad::Direct:
      *aKey = StealthExitKeyDirect();
      return true;
    case StealthExitRoad::Relay: {
      net::PcUdpSocks5Info info;
      info.mHost = aPlan.mHost;
      info.mPort = aPlan.mPort;
      info.mUser = aPlan.mUser;
      info.mPass = aPlan.mPass;
      *aKey = net::StealthSocksUdpPoolKey(info);
      return true;
    }
    case StealthExitRoad::None:
      break;
  }
  return false;
}

void StealthExitObserveHere(const StealthExitPlan& aPlan, const nsACString& aServers, std::function<void(bool)>&& aDone,
                            std::function<void()>&& aEnded) {
  nsTArray<StealthExitStunServer> servers = StealthExitStunServersFrom(aServers);
  nsCString key;
  if (!StealthExitKeyOfPlan(aPlan, &key) || servers.IsEmpty()) {
    (void)NS_DispatchToMainThread(NS_NewRunnableFunction("StealthExitObserveNothing", [done = std::move(aDone), ended = std::move(aEnded)] {
      done(false);
      if (ended) {
        ended();
      }
    }));
    return;
  }
  RefPtr<net::PcUdpProxy> proxy;
  if (aPlan.mRoad == StealthExitRoad::Relay) {
    net::PcUdpSocks5Info info;
    info.mHost = aPlan.mHost;
    info.mPort = aPlan.mPort;
    info.mUser = aPlan.mUser;
    info.mPass = aPlan.mPass;
    proxy = net::PcUdpProxy::Known(net::PcUdpProxy::Kind::Socks5, info);
  }
  RefPtr<StealthExitStunBinding> binding =
      new StealthExitStunBinding(std::move(key), std::move(proxy), std::move(servers), std::move(aDone),
                                 std::move(aEnded));
  StealthExitStunWhenIceIsReady([binding] { binding->Begin(); });
}

// The time nICEr's STUN client takes to give up on a server that does not answer, the one place the schedule is written. It is
// stun_client_ctx.cpp's: the values are read as nr_stun_client_ctx_create reads them (:75-97; the defaults are its own: 100 ms, factor
// 2, 7 transmits, a final wait of 16 retransmission timeouts), the wait after the first transmit is the retransmission timeout, each
// next one is the one before times the factor (:381-385), and the last transmit (request_ct >= maximum_transmits, :375-377) ADDS the
// final wait to the one before it. The client ends when the wait after the last transmit is over. With the defaults:
// 100+200+400+800+1600+3200+(3200+1600) = 11100 ms. The registry exists once nICEr was initialised in this process; a process where
// it was not (the parent, which asks no client) has the defaults. It is the last resort of the parent (StealthExitStunLimitGuard), not
// a wait of the command: the command waits for the fifth transmit of the client, an event.
uint32_t StealthExitStunLimitMs() {
  const bool registry = NR_reg_initted();
  UINT4 rto = 100;
  if (!registry || NR_reg_get_uint4(const_cast<char*>(NR_STUN_REG_PREF_CLNT_RETRANSMIT_TIMEOUT), &rto)) {
    rto = 100;
  }
  double factor = 2.0;
  if (!registry || NR_reg_get_double(const_cast<char*>(NR_STUN_REG_PREF_CLNT_RETRANSMIT_BACKOFF), &factor)) {
    factor = 2.0;
  }
  UINT4 transmits = 7;
  if (!registry || NR_reg_get_uint4(const_cast<char*>(NR_STUN_REG_PREF_CLNT_MAXIMUM_TRANSMITS), &transmits)) {
    transmits = 7;
  }
  UINT4 finalWait = 16 * rto;
  if (!registry || NR_reg_get_uint4(const_cast<char*>(NR_STUN_REG_PREF_CLNT_FINAL_RETRANSMIT_BACKOFF), &finalWait)) {
    finalWait = 16 * rto;
  }
  uint64_t total = 0;
  UINT4 wait = 0;  // timeout_ms of the client, an UINT4 it multiplies by the factor and truncates
  for (UINT4 sent = 1; sent <= transmits; ++sent) {
    if (sent >= transmits) {
      wait += finalWait;
    } else if (wait) {
      wait = static_cast<UINT4>(wait * factor);
    } else {
      wait = rto;
    }
    total += wait;
  }
  return static_cast<uint32_t>(total);
}

void StealthExitStunForceTransmitForTests() {
  nsCOMPtr<nsIEventTarget> sts = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID);
  if (sts) {
    SyncRunnable::DispatchToThread(sts, NS_NewRunnableFunction("StealthExitStunForce", [] {
      for (StealthExitStunBinding* binding : StealthExitStunBinding::Live()) {
        binding->ForceTransmitForTests();
      }
    }));
  }
}

void StealthExitStunEndAllForTests() {
  nsCOMPtr<nsIEventTarget> sts = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID);
  if (sts) {
    SyncRunnable::DispatchToThread(sts, NS_NewRunnableFunction("StealthExitStunEndAll", [] {
      const std::vector<StealthExitStunBinding*> live = StealthExitStunBinding::Live();
      for (StealthExitStunBinding* binding : live) {
        binding->EndForTests();
      }
    }));
  }
}

void StealthExitStunAllowLoopbackForTests(bool aAllow) { sAllowLoopbackForTests = aAllow; }

}  // namespace mozilla
