/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network)
 *
 * The IPv6 host address of a PeerConnection is the IPv6 address of its exit, never declared by the launch (nr_stealth_network.h)
 * and never drawn: it is born once, in the core's measurement of the exit, and it travels in the road of the context
 * (the token v6:<address> of network.trr.stealth.roads; net::StealthContextIPv6Of reads it). On a retail Windows PC the host
 * IPv6 address is the public address of the adapter, and the server reflexive address of the same exit is equal to it (nICEr
 * prunes that one with the permission, ice_component.cpp, ice_ctx.cpp). The engine has no adapter to read, so the guard of
 * nr_ice_set_local_addresses (nr_stealth_exit_addrs_guard, StealthExitReflex.cpp) gives the list the address the road carries,
 * whether or not the exit carries UDP and whether or not anything was observed on it.
 *
 * What this file keeps, apart from that, is the observation: the IPv6 address a STUN binding answered on an exit, under the key
 * of the exit. An exit is the road a socket leaves from: the direct road of this machine, or a SOCKS5 relay. A relay is named by
 * the key of its pool of UDP associations (nsSOCKSUDPIOLayer.cpp), so two PeerConnections that share a relay share an exit. The
 * socket thread writes (the hook of nr_ice_srvrflx_stun_finished_cb); the host IPv6 address of a PeerConnection does not read it.
 * Whether the PeerConnection has an IPv6 host address at all is a fact of the road of its context (net::StealthContextHasIPv6),
 * not of the launch's declaration.
 */

#ifndef mozilla_StealthExitReflex_h
#define mozilla_StealthExitReflex_h

#include "nsString.h"

// nICEr's type, named as nr_stealth_network.h does: this header does not include nICEr's.
struct nr_transport_addr_;
typedef struct nr_transport_addr_ nr_transport_addr;

namespace mozilla {

namespace net {
class PcUdpProxy;
}

// The exit a socket leaves from: the direct road of this machine (empty key) or a SOCKS5 relay (the key of its pool).
nsCString StealthExitKeyDirect();

// The exit of the UDP of a PeerConnection, from its proxy (what Firefox answered for its document, PcUdpProxy): no proxy
// object (a PeerConnection with no proxy config has plain sockets) or Direct is the direct road, Socks5 is the key of the
// pool of that relay. False for an exit that carries no UDP (Blocked) and for one that is not known yet (Resolving):
// *aKey is not touched then.
bool StealthExitKeyOfProxy(net::PcUdpProxy* aProxy, nsCString* aKey);

// Keeps the IPv6 address a STUN binding observed on the exit, replacing the one it kept; ignores an IPv4 address and the
// unspecified address. Any thread.
void StealthExitReflexSet(const nsACString& aExitKey, const nr_transport_addr& aReflex);

// The IPv6 address last observed on the exit; false when none ever was (*aOut is not touched). Any thread.
bool StealthExitReflexGet(const nsACString& aExitKey, nr_transport_addr* aOut);

// Tests only: forgets every exit, so a test starts from a machine that has observed nothing.
void StealthExitReflexForgetAllForTests();

}  // namespace mozilla

#endif  // mozilla_StealthExitReflex_h
