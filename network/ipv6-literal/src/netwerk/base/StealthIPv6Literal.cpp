/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthIPv6Literal.h"

#include "HttpConnectionBase.h"
#include "StealthExitFamily.h"
#include "mozilla/OriginAttributes.h"
#include "nsHttpConnectionInfo.h"
#include "nsSocketTransport2.h"
#include "nsString.h"
#include "prerr.h"

namespace mozilla::net {

PRErrorCode StealthIPv6ConnectError(const NetAddr& aAddr, bool aIPv6Disabled) {
  if (!aIPv6Disabled || aAddr.raw.family != AF_INET6) {
    return 0;
  }
  const IPv6Addr& ip = aAddr.inet6.ip;
  if (IPv6ADDR_IS_LOOPBACK(&ip)) {
    return 0;
  }
  // fe80::/10: an interface decides, the OS answers.
  if (ip.u8[0] == 0xfe && (ip.u8[1] & 0xc0) == 0x80) {
    return 0;
  }
  // An IPv4-mapped address is no route question; StealthConnectError has it.
  if (IPv6ADDR_IS_V4MAPPED(&ip)) {
    return 0;
  }
  // The same on every route table: Windows refuses these at connect().
  if (IPv6ADDR_IS_UNSPECIFIED(&ip) || ip.u8[0] == 0xff) {
    return PR_ADDRESS_NOT_AVAILABLE_ERROR;
  }
  return PR_NETWORK_UNREACHABLE_ERROR;
}

PRErrorCode StealthConnectError(const NetAddr& aAddr,
                                StealthConnectTarget aTarget,
                                bool aIPv6Disabled) {
  if (aTarget == StealthConnectTarget::kBehindSocksProxy) {
    return 0;
  }
  if (aTarget == StealthConnectTarget::kDirect &&
      aAddr.raw.family == AF_INET6) {
    const IPv6Addr& ip = aAddr.inet6.ip;
    // Windows: WSAEADDRNOTAVAIL on a V6ONLY socket, declared or not.
    if (IPv6ADDR_IS_V4MAPPED(&ip)) {
      return PR_ADDRESS_NOT_AVAILABLE_ERROR;
    }
  }
  return StealthIPv6ConnectError(aAddr, aIPv6Disabled);
}

PRStatus StealthConnect(PRFileDesc* aFd, const NetAddr& aAddr,
                        StealthConnectTarget aTarget, bool aExitHasIPv6,
                        const PRNetAddr* aPrAddr, PRIntervalTime aTimeout) {
  PRErrorCode error = StealthConnectError(aAddr, aTarget, !aExitHasIPv6);
  if (error) {
    PR_SetError(error, 0);
    return PR_FAILURE;
  }
  return PR_Connect(aFd, aPrAddr, aTimeout);
}

PRStatus StealthConnect(const NetAddr& aAddr, bool aProxyTransparent,
                        const nsACString& aProxyHost, bool aExitHasIPv6,
                        PRFileDesc* aFd, const PRNetAddr* aPrAddr,
                        PRIntervalTime aTimeout) {
  // Behind a SOCKS proxy mNetAddr is the destination, which the proxy reaches.
  StealthConnectTarget target = aProxyTransparent && !aProxyHost.IsEmpty()
                                    ? StealthConnectTarget::kBehindSocksProxy
                                    : StealthConnectTarget::kDirect;
  return StealthConnect(aFd, aAddr, target, aExitHasIPv6, aPrAddr, aTimeout);
}

struct StealthSocketTransportAccess {
  static PRStatus Connect(nsSocketTransport* aTransport, PRFileDesc* aFd,
                          const PRNetAddr* aPrAddr, PRIntervalTime aTimeout) {
    // The exit is the one of the transport's user context.
    return StealthConnect(
        aTransport->mNetAddr, aTransport->mProxyTransparent,
        aTransport->mProxyHost,
        StealthContextHasIPv6(aTransport->mOriginAttributes.mUserContextId),
        aFd, aPrAddr, aTimeout);
  }
};

PRStatus StealthConnect(nsSocketTransport* aTransport, PRFileDesc* aFd,
                        const PRNetAddr* aPrAddr, PRIntervalTime aTimeout) {
  return StealthSocketTransportAccess::Connect(aTransport, aFd, aPrAddr,
                                               aTimeout);
}

static PRStatus StealthHopConnectCall(PRFileDesc* aFd, const PRNetAddr* aPrAddr,
                                      PRIntervalTime aTimeout) {
  // The hop has no context: the exit is the launch's.
  return StealthConnect(aFd, NetAddr(aPrAddr),
                        StealthConnectTarget::kSocksProxyHop,
                        StealthLaunchExitHasIPv6(), aPrAddr, aTimeout);
}

PRConnectFN StealthHopConnect(nsSOCKSSocketInfo*, PRConnectFN) {
  return StealthHopConnectCall;
}

bool StealthUdpPeerIsUnreachable(const NetAddr& aPeer, bool aDirect,
                                 bool aExitHasIPv6) {
  // Only what the OS answers with "no route" is refused: the multicast and the
  // unspecified address answer something else, and the bind does not ask.
  return aDirect && !aExitHasIPv6 &&
         StealthIPv6ConnectError(aPeer, true) == PR_NETWORK_UNREACHABLE_ERROR;
}

bool StealthUdpPeerRefused(HttpConnectionBase* aConn, const NetAddr& aPeer,
                           bool aIsInTunnel) {
  nsHttpConnectionInfo* info = aConn ? aConn->ConnectionInfo() : nullptr;
  if (!info) {
    return false;
  }
  // Behind a proxy, or inside a tunnel, the peer is reached by the proxy; and
  // only an IPv6 peer is a question of the exit.
  if (aIsInTunnel || info->UsingProxy() || aPeer.raw.family != AF_INET6) {
    return false;
  }
  return StealthUdpPeerIsUnreachable(
      aPeer, true,
      StealthContextHasIPv6(info->GetOriginAttributes().mUserContextId));
}

}  // namespace mozilla::net
