/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthSessionResolver_h
#define mozilla_net_StealthSessionResolver_h

#include "nsIDNSService.h"
#include "nsStringFwd.h"

namespace mozilla {
class OriginAttributes;
}

namespace mozilla::net {

/**
 * A lookup is answered by DoH or by the host's resolver according to the user
 * context it belongs to, never according to the global mode.
 *
 * The global mode (network.trr.mode) stays 0, so a lookup that carries no mode
 * of its own is native. Every lookup enters the host resolver through
 * nsHostResolver::ResolveHost or DetachCallback, the two functions that build
 * the record key from the flags, and there its TRR mode bits are set:
 *  - the context of the lookup has a proxy: TRR_ONLY. The lookup is answered by
 *    DoH only, through the proxy of its context, and when DoH fails it fails
 *    (no fallback to the native resolver);
 *  - the context has none: "TRR disabled", the native resolver, as in retail.
 * Every other flag stays. A context without a proxy is therefore not coupled to
 * the proxied ones, which a global mode of 3 would do.
 *
 * Which contexts have a proxy is the transport pref
 * network.trr.stealth.contexts (StealthPrefList.yaml), written by Juggler: "*"
 * when the browser-wide proxy exists (every context without a proxy of its own
 * is proxied) and the decimal ids of the contexts that have their own. The
 * services that stay on as in retail and ask for "TRR disabled" (connectivity
 * checks, captive portal, OCSP) follow the context of their lookup this way
 * without being edited.
 *
 * Not touched:
 *  - the flag RESOLVE_DISABLE_TRR (a different bit): the main-thread
 *    synchronous resolve and the retries that skip a TRR-only attempt keep
 *    their meaning, and fail closed for a proxied lookup;
 *  - the names the TRR service excludes (network.trr.excluded-domains: the
 *    names of the proxies; and the built-in localhost and local): for them
 *    nsHostResolver::ComputeEffectiveTRRMode turns a TRR_ONLY request into a
 *    native one, as it does for any lookup;
 *  - the host name of the DoH server itself: the DoH request is a "TRR
 *    disabled" request on purpose (resolving the server through DoH would wait
 *    for itself), so that name keeps the flags it asked for.
 */

/**
 * True when the context aUserContextId has a proxy according to aList, the
 * value of network.trr.stealth.contexts: comma-separated tokens, spaces around
 * a token ignored. The token "*" matches every context, a token of decimal
 * digits matches the context with that id. Any other token (garbage, a sign, a
 * number with leading zeros such as "06", a number that does not fit 32 bits)
 * is ignored. The default context has the id 0. Pure.
 */
bool StealthContextHasProxy(uint32_t aUserContextId, const nsACString& aList);

/**
 * True when the decimal id aUserContextId is a token of aList, the same
 * tokenizer as StealthContextHasProxy but "*" matches nothing: the list is a
 * list of ids (the contexts that have a proxy of their own), the star of the
 * first list being the browser-wide proxy, which is no context's own. Pure.
 */
bool StealthContextIsListed(uint32_t aUserContextId, const nsACString& aList);

/**
 * The flags a lookup enters the host resolver with, pure: its TRR mode bits
 * are TRR_ONLY when aContextHasProxy and "TRR disabled" otherwise, every other
 * flag stays. When aHostIsTRRServer says the name is the DoH server's own, the
 * flags are returned as they are.
 */
nsIDNSService::DNSFlags StealthResolverFlags(nsIDNSService::DNSFlags aFlags,
                                             bool aContextHasProxy,
                                             bool aHostIsTRRServer);

/**
 * The hook of nsHostResolver: reads the pref, asks the TRR service for its
 * server (when there is one) and returns the flags to resolve with. aAttrs are
 * the attributes of the lookup, which carry its user context. Any thread.
 */
nsIDNSService::DNSFlags StealthFlagsFollowSession(
    const nsACString& aHost, const OriginAttributes& aAttrs,
    nsIDNSService::DNSFlags aFlags);


/**
 * The address family a lookup is made for, pure. nsDNSService::GetAFForLookup
 * gives PR_AF_INET to every standard (A/AAAA) lookup when the machine has no
 * IPv6 (the DNS IPv6 switch, a pref), and leaves the family of any other
 * kind of lookup alone (it is 0 there); the answer here is the same, with the
 * fact of the context's exit in place of the pref: a standard lookup of any
 * family but IPv4 (PR_AF_UNSPEC, and PR_AF_INET6 of the AAAA lookup of Happy
 * Eyeballs, which finds the A records a filter then drops) is PR_AF_INET when
 * the exit has no IPv6 (aExitHasIPv6 false), and every other lookup keeps aAf.
 */
uint16_t StealthLookupFamily(uint16_t aAf, uint16_t aType, bool aExitHasIPv6);

/**
 * What nsHostResolver::ResolveHost and DetachCallback do first with the flags
 * and the family they were given: the lookup resolves by the proxy of its
 * context (aFlags = StealthFlagsFollowSession(aHost, aAttrs, *aFlags)), and
 * for the family the exit of its context has (*aAf = StealthLookupFamily(*aAf,
 * aType, StealthContextHasIPv6(context))). aType is the record type the
 * lookup asks for.
 */
void StealthApplySessionFlags(const nsACString& aHost,
                              const OriginAttributes& aAttrs, uint16_t aType,
                              nsIDNSService::DNSFlags* aFlags, uint16_t* aAf);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthSessionResolver_h
