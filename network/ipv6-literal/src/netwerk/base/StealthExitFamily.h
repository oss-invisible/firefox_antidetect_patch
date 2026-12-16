/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthExitFamily_h
#define mozilla_net_StealthExitFamily_h

#include <stdint.h>

#include "nsStringFwd.h"

namespace mozilla::net {

/**
 * Whether the exit of a context has IPv6 is one fact, and it is read where the
 * retail Firefox receives the answer from the OS: the connect of a TCP socket
 * (StealthConnect), the bind of the UDP socket of HTTP/3
 * (StealthUdpPeerRefused) and the choice of the address of the CONNECT through
 * a proxy (StealthConnectTarget). A DNS lookup does not read it: it asks for A
 * and AAAA as the retail does, and the fact meets the answer when the browser
 * connects. It is never a pref the DNS code and the sockets share: Happy
 * Eyeballs, which takes the IPv6 addresses from the ipv6hint of an HTTPS record,
 * would still try one.
 *
 * Two sources, by what the context is:
 *  - A context with a proxy of its own (its decimal id is a token of the list
 *    network.trr.stealth.contexts, which Juggler writes): the exit is the
 *    proxy's, and it has IPv6 unless its id is a token of the list
 *    network.trr.stealth.contexts-without-ipv6.
 *  - Any other context: the exit is the one the launch declared (its proxy, if
 *    the browser has one, or this machine). The token "*" of the first list is
 *    that proxy of the launch, no context's own: it is no id, and a "*" in the
 *    second list is ignored.
 */

/**
 * The fact of the launch, pure: aDeclaration is the value of the variable
 * STEALTHFOX_WEBRTC_NETWORK, read with the one parser of the declared network
 * (nr_stealth_declared_has_ipv6). Without a declaration, or with one that does
 * not parse, it is true: a browser run by hand is a retail one. Always true in
 * a build without WebRTC.
 */
bool StealthLaunchHasIPv6From(const char* aDeclaration);

/**
 * The fact of this process's launch: StealthLaunchHasIPv6From of the
 * environment, read once. Any thread.
 */
bool StealthLaunchExitHasIPv6();

/**
 * The fact for one context, pure. aContextsWithProxy is the value of
 * network.trr.stealth.contexts and aContextsWithoutIPv6 the value of
 * network.trr.stealth.contexts-without-ipv6: both are read with the one
 * tokenizer of the session resolver (StealthContextIsListed: decimal ids only,
 * "*" and anything else ignored). A context whose id is on the first list is
 * true unless its id is on the second; any other is aLaunchHasIPv6.
 */
bool StealthExitHasIPv6(uint32_t aUserContextId,
                        const nsACString& aContextsWithProxy,
                        const nsACString& aContextsWithoutIPv6,
                        bool aLaunchHasIPv6);

/**
 * The fact for one context, from the two prefs and the launch. Any thread.
 */
bool StealthContextHasIPv6(uint32_t aUserContextId);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthExitFamily_h
