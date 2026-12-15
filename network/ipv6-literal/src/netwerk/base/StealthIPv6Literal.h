/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthIPv6Literal_h
#define mozilla_net_StealthIPv6Literal_h

#include "mozilla/net/DNS.h"
#include "prerror.h"
#include "nsStringFwd.h"
#include "prio.h"

class nsSOCKSSocketInfo;

namespace mozilla::net {

class HttpConnectionBase;
class nsSocketTransport;

/**
 * When the exit of a context has no IPv6 (StealthContextHasIPv6, see
 * StealthExitFamily.h), a hostname never resolves to an IPv6 address, but a
 * literal does: nsHostResolver::FromIPLiteral gives http://[2001:db8::1]/
 * straight to the socket, and the host's own IPv6 route decides. The exit has
 * none, so the connection fails the way connect() fails on a Windows machine
 * that has the IPv6 stack and no IPv6 route.
 *
 * StealthIPv6ConnectError is that answer for one destination, as an NSPR
 * error code (0 = connect as usual). It is pure: aIPv6Disabled is "the exit has
 * no IPv6".
 *  - A global, unique-local, site-local or other routable address: no route,
 *    WSAENETUNREACH, PR_NETWORK_UNREACHABLE_ERROR.
 *  - The unspecified address and a multicast address: WSAEADDRNOTAVAIL,
 *    PR_ADDRESS_NOT_AVAILABLE_ERROR, whatever the routes are.
 *  - ::1 connects. A link-local address (fe80::/10) is left to the OS: it
 *    needs an interface, and what comes back is the OS's own. An IPv4-mapped
 *    address is not a route question: StealthConnectError judges it.
 * Both codes become NS_ERROR_CONNECTION_REFUSED in ErrorAccordingToNSPR
 * (NS_ERROR_PROXY_CONNECTION_REFUSED when the socket goes to a proxy).
 */
PRErrorCode StealthIPv6ConnectError(const NetAddr& aAddr, bool aIPv6Disabled);

/**
 * What the address in front of a connect is.
 *  - kDirect: an address this host connects to, chosen by a page or by DNS.
 *  - kBehindSocksProxy: the destination of a connection a SOCKS proxy makes;
 *    the proxy reaches it, not this host, so it is never refused.
 *  - kSocksProxyHop: the SOCKS layer's own connection to its proxy. The
 *    address may be an IPv4-mapped one that the layer built itself (the NSPR
 *    IPv6-to-IPv4 emulation layer needs it), which is not a page's literal.
 */
enum class StealthConnectTarget {
  kDirect,
  kBehindSocksProxy,
  kSocksProxyHop,
};

/**
 * StealthConnectError is the answer for one connect, as an NSPR error code
 * (0 = connect as usual). It is pure: aIPv6Disabled is "the exit has no IPv6".
 *  - kBehindSocksProxy: 0.
 *  - A direct connection to an IPv4-mapped literal (::ffff:0:0/96, not
 *    ::ffff:0:a.b.c.d and not ::a.b.c.d): WSAEADDRNOTAVAIL,
 *    PR_ADDRESS_NOT_AVAILABLE_ERROR, on every OS and whatever the exit
 *    has. A Firefox-style socket has IPV6_V6ONLY on, and a Windows connect()
 *    to a mapped address fails; a dual-stack Linux socket would connect over
 *    IPv4. The SOCKS hop is exempt (see kSocksProxyHop).
 *  - Otherwise StealthIPv6ConnectError.
 */
PRErrorCode StealthConnectError(const NetAddr& aAddr,
                                StealthConnectTarget aTarget,
                                bool aIPv6Disabled);

/**
 * PR_Connect(aFd, aPrAddr, aTimeout) unless StealthConnectError refuses aAddr
 * (the same address as aPrAddr), in which case nothing is sent: PR_FAILURE and
 * the error, as a failed connect() leaves it. aExitHasIPv6 is the fact of the
 * exit this connection goes out by (StealthContextHasIPv6 of its context;
 * StealthLaunchExitHasIPv6 where there is no context).
 */
PRStatus StealthConnect(PRFileDesc* aFd, const NetAddr& aAddr,
                        StealthConnectTarget aTarget, bool aExitHasIPv6,
                        const PRNetAddr* aPrAddr, PRIntervalTime aTimeout);

/**
 * The connect of nsSocketTransport::InitiateSocket (every direct TCP connection: pages, fetch, XHR, WebSocket,
 * Happy Eyeballs, DoH, a connection to an HTTP proxy), in place of PR_Connect(aFd, aPrAddr, aTimeout). It takes the
 * transport's own fields and decides the target as the transport knows it: when the transport is transparent
 * (aProxyTransparent) and has a proxy host (aProxyHost not empty), aAddr is the destination of a connection a SOCKS
 * proxy makes, which the proxy reaches, not this host (kBehindSocksProxy); otherwise it is a direct connection
 * (kDirect). Then it is the connect above with that target.
 */
PRStatus StealthConnect(const NetAddr& aAddr, bool aProxyTransparent,
                        const nsACString& aProxyHost, bool aExitHasIPv6,
                        PRFileDesc* aFd, const PRNetAddr* aPrAddr,
                        PRIntervalTime aTimeout);

/**
 * The same connect as the transport calls it, in place of PR_Connect(aFd, aPrAddr, aTimeout): the transport's own
 * mNetAddr, mProxyTransparent and mProxyHost are the three arguments above, and the fact of the exit is the one of the
 * transport's user context (mOriginAttributes.mUserContextId; nsSocketTransport has one friend of ours,
 * StealthSocketTransportAccess).
 */
PRStatus StealthConnect(nsSocketTransport* aTransport, PRFileDesc* aFd,
                        const PRNetAddr* aPrAddr, PRIntervalTime aTimeout);

/**
 * The connect of nsSOCKSSocketInfo::ConnectToProxy to its proxy: the function that is called in the place of
 * fd->lower->methods->connect, which is aConnect, the layer's own. The target is the SOCKS hop, which is what aSocksSocketInfo
 * being the layer's own socket info says. The function returned is the connect above with that target: it takes the address
 * of the proxy from the call's own argument, as the layer built it (an IPv4-mapped one when the layer needs it, which is not a
 * page's literal; it has no context, so the fact of the exit is the launch's), and sends nothing when the hop is refused (the route rule): PR_FAILURE and the error, as a failed connect()
 * leaves it; the caller reads PR_GetError() right after. When it is not refused it is PR_Connect(aFd, ...), which is
 * aFd->methods->connect(aFd, ...), aConnect itself (aFd is the layer below, fd->lower).
 */
PRConnectFN StealthHopConnect(nsSOCKSSocketInfo* aSocksSocketInfo,
                              PRConnectFN aConnect);

/**
 * The UDP socket of an HTTP/3 connection, as it is bound: a peer that is a
 * routable IPv6 address, for a connection that goes out of this machine
 * directly (aDirect: no proxy, not inside a tunnel), when the exit has no IPv6.
 * The OS of a machine with no IPv6 route refuses it (WSAENETUNREACH), and Happy
 * Eyeballs takes the IPv4 address; the bind of a socket of that family is where
 * a host that has IPv6 would let it through. Pure. The address class is the one
 * of StealthIPv6ConnectError that has no route: loopback, link-local,
 * IPv4-mapped, multicast and the unspecified address are not refused.
 */
bool StealthUdpPeerIsUnreachable(const NetAddr& aPeer, bool aDirect,
                                 bool aExitHasIPv6);

/**
 * The hook of HttpConnectionUDP::InitCommon, before the socket is bound: true
 * when the connection's peer is refused (StealthUdpPeerIsUnreachable for its
 * connection info: no proxy, not in a tunnel, the exit of its user context).
 * The caller fails the connection with NS_ERROR_CONNECTION_REFUSED, the answer
 * of ErrorAccordingToNSPR for the OS's refusal.
 */
bool StealthUdpPeerRefused(HttpConnectionBase* aConn, const NetAddr& aPeer,
                           bool aIsInTunnel);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthIPv6Literal_h
