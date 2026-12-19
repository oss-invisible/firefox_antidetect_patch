/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh)
//
// The connection to the DoH server of a browser context behind a proxy, opened when the road of the context is born and not at its first
// lookup.
//
// Behind a proxy every context that is not the default one has its own connection to the DoH server: the key of the connection carries
// the user context (StealthTRRConnectionAttributes, netwerk/ipc/StealthTRRContext.cpp), so the first lookup of a context finds nothing
// open and pays the connection to the proxy, the CONNECT and the TLS handshake with the server inside the DNS phase of its first
// navigation. Mozilla opens the connection of its DoH server ahead of the first lookup too (TRRService::MaybeSpeculativeConnectToTRR,
// netwerk/dns/TRRService.cpp), for the one connection the browser has; here the same is done for the connection of a context.
//
// How: a channel of the DoH server is made as the one of a lookup is (the same URI of the service, the same context in its load info, the
// same load flag, the same request mode, the same flag of a service channel), so that its proxy comes from the same filter and its
// connection info is built, by the same code (TRRServiceChannel::BeginConnect), with the same key. It carries a mark, a property of the
// channel, and Mozilla's code is not copied: where the channel would start its transaction (TRRServiceChannel::Connect) a guard of ours
// asks the connection manager for a speculative connection with the connection info the channel has just finished, and ends the channel
// with no transaction (StealthTRRWarmConnect). No query is made. The first lookup of the context finds the connection open or being opened
// and claims it, as it claims any speculative connection.
//
// One connection for a key: when the entry of the connection manager for the key of the warm already has a connection or an attempt at one (a warm that
// came before, or a lookup that is opening its connection), the speculative connection of the warm is dropped there (StealthConnectSpeculationPending,
// netwerk/protocol/http/StealthConnectTarget.h), and no second socket and no second CONNECT reach the proxy.

#ifndef mozilla_net_StealthTRRWarm_h
#define mozilla_net_StealthTRRWarm_h

#include <cstdint>

#include "mozilla/AlreadyAddRefed.h"
#include "nscore.h"

class nsIChannel;
class nsIEventTarget;
class nsIURI;

namespace mozilla::net {

class SpeculativeTransaction;
class TRRService;

// The friend of TRRService and of DNSUtils that the warm and its gtest go through: what the warm needs of the two private members, and nothing else.
//  - LookupTarget: the target the lookups of the service run on (TRRService::MainThreadOrTRRTarget, the one function TRR::DefaultTarget asks), so
//    the warm runs where a lookup runs, whatever the service decides (its thread, the socket thread, or the main thread after a proxy that asked for
//    credentials);
//  - CreateDoHChannel: the channel of the DoH server made as TRR makes it for a lookup (DNSUtils::CreateChannelHelper).
struct StealthTRRWarmAccess {
  static already_AddRefed<nsIEventTarget> LookupTarget(TRRService* aService);
  static nsresult CreateDoHChannel(nsIURI* aUri, nsIChannel** aResult);
};

/**
 * Opens the connection to the DoH server of the browser context aUserContextId, which the first lookup of the context would open. Parent
 * process, main thread; nothing waits for it: the work goes to the target the lookups of the DoH service run on, and the call returns at
 * once. Nothing is done:
 *  - for the default context (the connection of the browser is Mozilla's);
 *  - when the lookups of the context do not go to the DoH of the session. The decision is the one the resolver takes for every lookup
 *    (StealthLookupGoesToSessionDoH, StealthSessionResolver.h), read from the roads the session declared (network.trr.stealth.roads), so
 *    a context with no proxy, and a browser with no TRR service, are left as they are;
 *  - when the service has no server, or sends its requests by oblivious HTTP (the connection is then to a relay, which no lookup of ours
 *    asks for), or its lookups run on the main thread (the target TRR::DefaultTarget gives, TRRService::MainThreadOrTRRTarget: a channel made
 *    there is an HTTP channel with no guard, and opening it would send a request). Otherwise the work runs on that same target.
 */
void StealthWarmTheDoHOfAContext(uint32_t aUserContextId);

/**
 * True when aTransaction is the speculative transaction the warm gave the connection manager (StealthTRRWarmConnect makes it, a subclass of
 * SpeculativeTransaction with an IID of its own; it is recognised by its type, as StealthTunnelSpeculation is). Any thread. It never asks the
 * callbacks of the transaction for anything: those of a speculative connection of Mozilla's are a page's or a service's, and an interface asked
 * of them from the socket thread may touch what belongs to the main thread. The guard of the manager (StealthConnectSpeculationPending,
 * netwerk/protocol/http/StealthConnectTarget.h) drops the speculative connection of the warm when its connection entry already has a
 * connection or an attempt at one; no other speculative connection is asked.
 */
bool StealthTRRWarmIsSpeculation(SpeculativeTransaction* aTransaction);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthTRRWarm_h
