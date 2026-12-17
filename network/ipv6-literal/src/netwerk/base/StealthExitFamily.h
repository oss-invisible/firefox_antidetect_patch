/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthExitFamily_h
#define mozilla_net_StealthExitFamily_h

#include <stdint.h>

#include "nsError.h"
#include "nsStringFwd.h"
#include "nsTArrayForwardDeclare.h"

class nsIDNSAddrRecord;

namespace mozilla::net {

union NetAddr;

/**
 * Whether the exit of a context has IPv6, and whether it has IPv4, are two
 * facts, and each is read where the retail Firefox receives the answer from the
 * OS: the connect of a TCP socket (StealthConnect), the bind of the UDP socket
 * of HTTP/3 (StealthUdpPeerRefused) and the address a connection takes from a
 * DNS record: the CONNECT through a proxy (StealthConnectTarget) takes it by
 * one rule, StealthNextAddrOfTheExit. A DNS lookup does not read it to choose
 * what it asks: it asks for A and AAAA as the retail does. The record a lookup
 * of the session finishes with is ordered by it (StealthSessionOrderOfTheExit,
 * by StealthExitFamilyFirst), as the resolver of the OS orders the answer of a
 * host with no IPv6 route, and the fact meets the answer when the browser
 * connects. It is never a pref the DNS code and the sockets share: Happy
 * Eyeballs, which takes the IPv6 addresses from the ipv6hint of an HTTPS
 * record, would still try one.
 *
 * Two sources, by what the context is:
 *  - A context with a proxy of its own (its decimal id is a token of the list
 *    network.trr.stealth.contexts, which Juggler writes): the exit is the
 *    proxy's, and it has IPv6 unless its id is a token of the list
 *    network.trr.stealth.contexts-without-ipv6, and IPv4 unless its id is a
 *    token of the list network.trr.stealth.contexts-without-ipv4.
 *  - Any other context: the exit is the one the launch declared (its proxy, if
 *    the browser has one, or this machine). The token "*" of the first list is
 *    that proxy of the launch, no context's own: it is no id, and a "*" in the
 *    other two lists is ignored.
 * An exit has at least one family: the launch declaration with neither is
 * refused by its parser, and Juggler lists a context in only one of the two
 * lists.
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
 * The fact of the launch, pure, and not the twin of StealthLaunchHasIPv6From:
 * the IPv4 of the exit is not read from the declared network of WebRTC but from
 * a variable of its own, STEALTHFOX_EXIT_HAS_NO_IPV4, and aHasNoIPv4 is its
 * value (nullptr when the variable is absent). The exit has no IPv4 only when
 * the value is exactly "1"; absent, empty, "0" or any other value is an exit
 * with IPv4, as a client that does not know the field has always meant. The
 * declaration of WebRTC says nothing of it: "v4=none" only leaves IPv4 out of
 * the interface list of WebRTC, and an IPv4 address in it does not give the
 * exit one.
 */
bool StealthLaunchHasIPv4From(const char* aHasNoIPv4);

/**
 * The fact of this process's launch: StealthLaunchHasIPv4From of the
 * environment, read once. Any thread.
 */
bool StealthLaunchExitHasIPv4();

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

/**
 * The fact for one context, pure, the twin of StealthExitHasIPv6.
 * aContextsWithProxy is the value of network.trr.stealth.contexts and
 * aContextsWithoutIPv4 the value of network.trr.stealth.contexts-without-ipv4,
 * read with the same tokenizer: a context whose id is on the first list is true
 * unless its id is on the second; any other is aLaunchHasIPv4.
 */
bool StealthExitHasIPv4(uint32_t aUserContextId,
                        const nsACString& aContextsWithProxy,
                        const nsACString& aContextsWithoutIPv4,
                        bool aLaunchHasIPv4);

/**
 * The fact for one context, from the two prefs and the launch. Any thread.
 */
bool StealthContextHasIPv4(uint32_t aUserContextId);

/**
 * The one rule of the address a connection takes from a DNS record, pure: an
 * address is one the exit can reach when the exit has the family of the address
 * (IPv4 and an IPv4 address, or IPv6 and an IPv6 address). The retail connects
 * to the first address its host can reach, and a host with no route in a family
 * reaches no address of it.
 */
bool StealthExitHasFamilyOf(const NetAddr& aAddr, bool aExitHasIPv4,
                            bool aExitHasIPv6);

/**
 * The order of a finished record on an exit, by the same rule: the addresses
 * the exit has the family of (StealthExitHasFamilyOf) first, the others after
 * them, each in the order it came in (a stable partition). The retail on a
 * host with no IPv6 route receives the IPv4 addresses first from the resolver
 * of the OS, and the IPv6 ones first on a host with no IPv4 route. Writes *aOut
 * and returns true only when the order changes; otherwise returns false and
 * leaves *aOut alone. Pure.
 */
bool StealthExitFamilyFirst(const nsTArray<NetAddr>& aAddrs, bool aExitHasIPv4,
                            bool aExitHasIPv6, nsTArray<NetAddr>* aOut);

/**
 * The address a connection takes from a DNS record, by the rule above: the
 * first address of the record, from where its iterator stands and in the order
 * of the record, that StealthExitHasFamilyOf accepts, with the port aPort
 * (GetNextAddr sets it). The retail connects to the first address its host can
 * reach: through an exit with both families that is the first address, through
 * one with no IPv6 route the first IPv4 address, through one with no IPv4 route
 * the first IPv6 address. The order of the record and the
 * iteration of Mozilla, its blocklist included, are kept because the addresses
 * come from GetNextAddr. NS_OK with the address; when the record gave addresses
 * and none is of a family the exit has, NS_ERROR_CONNECTION_REFUSED, as the
 * retail refuses a name that has only an AAAA record on a host with no IPv6
 * (and one that has only an A record on a host with no IPv4);
 * when it gave none, the error GetNextAddr returned (NS_ERROR_NOT_AVAILABLE for
 * a record with no address left).
 */
nsresult StealthNextAddrOfTheExit(nsIDNSAddrRecord* aRecord, uint16_t aPort,
                                  bool aExitHasIPv4, bool aExitHasIPv6,
                                  NetAddr* aAddr);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthExitFamily_h
