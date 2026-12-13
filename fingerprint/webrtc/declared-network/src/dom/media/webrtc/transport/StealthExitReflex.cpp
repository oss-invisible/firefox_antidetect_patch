/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): see StealthExitReflex.h. */

#include "StealthExitReflex.h"

#include <stdio.h>  // M74-TEMP-LOG: temporary diagnosis, removed after the run (snprintf)
#include <string.h>

#include <map>
#include <string>
#include <vector>

#include "StealthExitFamily.h"
#include "StealthIceResolverContext.h"
#include "StealthPcUdpProxy.h"
#include "mozilla/BaseProfilerUtils.h"  // M74-TEMP-LOG: temporary diagnosis, removed after the run
#include "mozilla/HashFunctions.h"  // M74-TEMP-LOG: temporary diagnosis, removed after the run
#include "mozilla/RefPtr.h"
#include "mozilla/StaticMutex.h"
#include "nr_socket_proxy_config.h"
#include "nsSOCKSUDPIOLayer.h"

// nICEr is C++: its headers are not wrapped in extern "C". After Mozilla's headers: csi_platform.h defines strlcpy and the
// log levels as macros (nr_socket_prsock.cpp keeps them away from Mozilla's includes), as nr_stealth_network.cpp does.
// clang-format off
#include <csi_platform.h>
#include "nr_api.h"
#include "transport_addr.h"
#include "local_addr.h"
#include "nr_socket.h"
#include "nr_socket_local.h"
#include "ice_ctx.h"
#include "ice_candidate.h"
#include "nr_stealth_addrs.h"
// clang-format on

#include "nr_stealth_network.h"
#include "nricectx.h"

namespace mozilla {

namespace {

// The exits of a browser are the direct road and the relays of its contexts: a handful. The bound only keeps a long
// session that goes through many relays from growing without end; the oldest key goes first.
constexpr size_t kMaxExits = 256;

StaticMutex sMutex;

// Under sMutex. A function-local static that is not destroyed: the socket thread may still write at shutdown.
std::map<std::string, nr_transport_addr>& Deposit() {
  static auto* sDeposit = new std::map<std::string, nr_transport_addr>();
  return *sDeposit;
}

std::string Key(const nsACString& aExitKey) { return std::string(aExitKey.BeginReading(), aExitKey.Length()); }

// M74-TEMP-LOG: temporary diagnosis, removed after the run. The key holds the proxy's credentials: a log gets only its short hash.
uint32_t TempLogKeyHash(const std::string& aKey) { return HashString(aKey.data(), aKey.length()); }

// M74-TEMP-LOG: temporary diagnosis, removed after the run.
const char* TempLogKeyKind(const std::string& aKey) { return aKey.empty() ? "direct" : "socks5"; }

// M74-TEMP-LOG: temporary diagnosis, removed after the run. The number of keys of the deposit and the short hash of each.
std::string TempLogDepositKeys(const std::map<std::string, nr_transport_addr>& aDeposit) {
  std::string out;
  for (const auto& entry : aDeposit) {
    char one[16];
    snprintf(one, sizeof(one), " %08x", static_cast<unsigned>(TempLogKeyHash(entry.first)));
    out += one;
  }
  return out;
}

// The IPv6 entry nr_stealth_declared_addrs puts in the list of an exit that has IPv6: the unspecified address.
bool IsPlaceholder(const nr_local_addr& aAddr) {
  return aAddr.addr.ip_version == NR_IPV6 && nr_stealth_addr_is_wildcard_ip(&aAddr.addr);
}

// The NrIceCtx behind a nICEr context: the object of the socket factory it was given (NrIceCtx::Initialize). A context
// whose factory is another one (a unit test's own) is no NrIceCtx's, and gives null.
NrIceCtx* NrIceCtxOf(nr_ice_ctx* aCtx) {
  nr_socket_factory* factory = aCtx ? aCtx->socket_factory : nullptr;
  if (!factory || !factory->obj || !factory->vtbl || factory->vtbl->create_socket != nr_socket_local_create) {
    return nullptr;
  }
  return static_cast<NrIceCtx*>(factory->obj);
}

// The user context of the PeerConnection of `aCtx` and the proxy its UDP leaves by. A context with no proxy config (not
// a PeerConnection's, or a test's) is the default context with plain sockets.
void PeerConnectionOf(nr_ice_ctx* aCtx, uint32_t* aUserContextId, RefPtr<net::PcUdpProxy>* aProxy) {
  *aUserContextId = 0;
  *aProxy = nullptr;
  if (NrIceCtx* ice = NrIceCtxOf(aCtx)) {
    if (NrSocketProxyConfig* config = ice->GetProxyConfig().get()) {
      *aUserContextId = StealthIceResolverAttributes(*config).mUserContextId;
      *aProxy = config->UdpProxy();
    }
  }
}

// The address the engine observed on the exit of the PeerConnection of `aCtx`, when that PeerConnection has IPv6.
bool ReflexOfTheExit(nr_ice_ctx* aCtx, nr_transport_addr* aReflex) {
  uint32_t userContextId;
  RefPtr<net::PcUdpProxy> proxy;
  PeerConnectionOf(aCtx, &userContextId, &proxy);
  if (!net::StealthContextHasIPv6(userContextId)) {
    r_log(NR_LOG_STUN, LOG_DEBUG, "Stealth: the context of this connection has no IPv6: no IPv6 host address");
    return false;
  }
  nsCString key;
  if (!StealthExitKeyOfProxy(proxy, &key)) {
    r_log(NR_LOG_STUN, LOG_DEBUG, "Stealth: the exit of this connection carries no UDP or is not known: no IPv6 host address");
    return false;
  }
  if (!StealthExitReflexGet(key, aReflex)) {
    // An OPEN DEFECT, not a declared difference: the connection started before the observation of its exit answered (or none did), so
    // it takes the IPv4 address alone. No cell of the lab measures this against retail; the cell it needs is "IPv6 STUN unreachable,
    // IPv6 TCP working", and the design that removes it at birth comes later. At the level the neighbouring session facts are written
    // at (nr_stealth_network.cpp, Fail), so a diagnosis log has it.
    r_log(NR_LOG_STUN, LOG_ERR,
          "Stealth: no IPv6 address observed yet on the exit of this connection: it gathers on IPv4 alone, no IPv6 host address");
    return false;
  }
  return true;
}

// `aEntry` (the placeholder) with the address `aReflex` in place of its own: the adapter's name, type, speed and flags stay.
bool WithReflex(nr_local_addr* aEntry, const nr_transport_addr& aReflex) {
  char ip[64];
  nr_transport_addr addr;
  if (nr_transport_addr_get_addrstring(&aReflex, ip, sizeof(ip)) ||
      nr_str_port_to_transport_addr(ip, nullptr, 0, aEntry->addr.protocol, &addr) || addr.ip_version != NR_IPV6 ||
      nr_stealth_addr_is_wildcard_ip(&addr)) {
    return false;
  }
  (void)strlcpy(addr.ifname, aEntry->addr.ifname, sizeof(addr.ifname));
  aEntry->addr = addr;
  return true;
}

}  // namespace

nsCString StealthExitKeyDirect() { return nsCString(); }

bool StealthExitKeyOfProxy(net::PcUdpProxy* aProxy, nsCString* aKey) {
  if (!aProxy) {
    *aKey = StealthExitKeyDirect();
    return true;
  }
  net::PcUdpSocks5Info info;
  switch (aProxy->GetKind(&info)) {
    case net::PcUdpProxy::Kind::Direct:
      *aKey = StealthExitKeyDirect();
      return true;
    case net::PcUdpProxy::Kind::Socks5:
      *aKey = net::StealthSocksUdpPoolKey(info);
      return true;
    case net::PcUdpProxy::Kind::Blocked:
    case net::PcUdpProxy::Kind::Resolving:
      break;
  }
  return false;
}

void StealthExitReflexSet(const nsACString& aExitKey, const nr_transport_addr& aReflex) {
  if (aReflex.ip_version != NR_IPV6 || nr_stealth_addr_is_wildcard_ip(&aReflex)) {
    return;
  }
  StaticMutexAutoLock lock(sMutex);
  auto& deposit = Deposit();
  const std::string key = Key(aExitKey);
  if (deposit.size() >= kMaxExits && deposit.find(key) == deposit.end()) {
    deposit.erase(deposit.begin());
  }
  deposit[key] = aReflex;
  // M74-TEMP-LOG: temporary diagnosis, removed after the run
  r_log(NR_LOG_STUN, LOG_DEBUG, "Stealth (M74-TEMP-LOG): deposit set pid=%d kind=%s key-hash=%08x keys=%u",
        static_cast<int>(baseprofiler::profiler_current_process_id().ToNumber()), TempLogKeyKind(key), static_cast<unsigned>(TempLogKeyHash(key)),
        static_cast<unsigned>(deposit.size()));
}

bool StealthExitReflexGet(const nsACString& aExitKey, nr_transport_addr* aOut) {
  StaticMutexAutoLock lock(sMutex);
  auto& deposit = Deposit();
  const std::string key = Key(aExitKey);  // M74-TEMP-LOG: temporary diagnosis, removed after the run (the key was a temporary)
  auto found = deposit.find(key);
  if (found == deposit.end()) {
    // M74-TEMP-LOG: temporary diagnosis, removed after the run
    r_log(NR_LOG_STUN, LOG_DEBUG, "Stealth (M74-TEMP-LOG): deposit get pid=%d kind=%s key-hash=%08x miss keys=%u hashes:%s",
          static_cast<int>(baseprofiler::profiler_current_process_id().ToNumber()), TempLogKeyKind(key), static_cast<unsigned>(TempLogKeyHash(key)),
          static_cast<unsigned>(deposit.size()), TempLogDepositKeys(deposit).c_str());
    return false;
  }
  // M74-TEMP-LOG: temporary diagnosis, removed after the run
  r_log(NR_LOG_STUN, LOG_DEBUG, "Stealth (M74-TEMP-LOG): deposit get pid=%d kind=%s key-hash=%08x hit",
        static_cast<int>(baseprofiler::profiler_current_process_id().ToNumber()), TempLogKeyKind(key), static_cast<unsigned>(TempLogKeyHash(key)));
  *aOut = found->second;
  return true;
}

void StealthExitReflexForgetAllForTests() {
  StaticMutexAutoLock lock(sMutex);
  Deposit().clear();
}

}  // namespace mozilla

/* nr_ice_set_local_addresses, first statement (nr_stealth_addrs.h): the list with the IPv6 placeholder becomes the list of
 * the exit of this PeerConnection, and nICEr's own function runs on it, whole, so its filter judges the true address. The
 * second call finds no placeholder and returns 0: Mozilla's body runs once, on the list a retail PC would have. */
extern "C" int nr_stealth_exit_addrs_guard(nr_ice_ctx* aCtx, nr_local_addr* aAddrs, int aCount, int* aStatus) {
  if (!aAddrs || aCount <= 0) {
    return 0;
  }
  bool hasPlaceholder = false;
  for (int i = 0; i < aCount; ++i) {
    hasPlaceholder = hasPlaceholder || mozilla::IsPlaceholder(aAddrs[i]);
  }
  if (!hasPlaceholder) {
    return 0;
  }

  nr_transport_addr reflex;
  const bool haveReflex = mozilla::ReflexOfTheExit(aCtx, &reflex);

  std::vector<nr_local_addr> out;
  out.reserve(aCount);
  for (int i = 0; i < aCount; ++i) {
    nr_local_addr entry;
    memset(&entry, 0, sizeof(entry));
    if (nr_local_addr_copy(&entry, &aAddrs[i])) {
      *aStatus = R_INTERNAL;
      return 1;
    }
    if (mozilla::IsPlaceholder(aAddrs[i]) && (!haveReflex || !mozilla::WithReflex(&entry, reflex))) {
      continue;  // this connection has no IPv6 address: it gathers on IPv4 alone
    }
    out.push_back(entry);
  }
  *aStatus = nr_ice_set_local_addresses(aCtx, out.data(), static_cast<int>(out.size()));
  return 1;
}

/* nr_ice_srvrflx_stun_finished_cb, around the mapped address (nr_stealth_addrs.h): an IPv6 address a STUN binding observed is
 * the address of the exit of this candidate's PeerConnection; `aMapped` goes back unchanged. */
extern "C" nr_transport_addr* nr_stealth_exit_reflex_observed(void* aCand, nr_transport_addr* aMapped) {
  if (aCand && aMapped && aMapped->ip_version == NR_IPV6) {
    uint32_t userContextId;
    RefPtr<mozilla::net::PcUdpProxy> proxy;
    mozilla::PeerConnectionOf(static_cast<nr_ice_candidate*>(aCand)->ctx, &userContextId, &proxy);
    nsCString key;
    if (mozilla::StealthExitKeyOfProxy(proxy, &key)) {
      mozilla::StealthExitReflexSet(key, *aMapped);
    }
  }
  return aMapped;
}
