/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network)
 *
 * The first observation of an exit (StealthExitReflex.h keeps what is observed). The IPv6 host address of a PeerConnection is
 * the IPv6 address a STUN binding answered on its exit, and the first PeerConnection has to find it already there: the ICE
 * context reads the deposit before it gathers. So the engine asks once per exit, when the exit is decided (Juggler:
 * Browser.setBrowserProxy, Browser.setNoBrowserProxy, Browser.setContextProxy), and the command answers after the answer or
 * the end of the wait, so that no page starts before.
 *
 *   which exits   only one that has IPv6 and a road for UDP: this machine's own road, or a SOCKS5 proxy the session measured
 *                 coherent (PcUdpProxy::KindFor, the rule of the PeerConnection's own sockets). Any other proxy, and an exit
 *                 without IPv6, observes nothing and answers at once.
 *   the question  one STUN binding request over a UDP socket on the IPv6 wildcard, to an IPv6 literal of the pref
 *                 stealthfox.network.exit_stun_servers, all of them at once on the same socket: the first answer wins. The host
 *                 is never read: no connect-and-getsockname, no adapter.
 *   the road      the socket is one of ICE (NrSocket), with the SOCKS5 UDP layer pushed on it as the PeerConnections' sockets
 *                 get it, so a relay is asked through the same pool of associations, under the same key.
 *   the timing    nICEr's own STUN client (stun_client_ctx.cpp): its retransmissions and its final wait, from the registry
 *                 values the PeerConnections use. Nothing of them is written here.
 *   the process   where the ICE contexts live: the socket process when the PeerConnections' sockets are made there
 *                 (media.peerconnection.mtransport_process), the parent otherwise.
 *
 * The wait: nICEr's client ends by itself (StealthExitStunLimitMs, one limit however many servers) and keeps the answer in the deposit
 * whenever it comes, but the command that decided the exit answers when the client makes its fifth transmit toward a server, which is
 * the end of its first four waits: an event of the client, so it follows the schedule of nICEr's registry by itself. The parent also
 * settles its promise false after the limit of the client (a guard) if the process that observes never answers: a socket process that
 * does not start or dies. A PeerConnection that starts before the answer gathers on IPv4 alone, and the ICE guard writes that in the
 * log (StealthExitReflex.cpp). That is an OPEN DEFECT, not a declared difference: no cell of the lab measures it against retail.
 * The design that removes it at birth comes later.
 * A binding that fails leaves that exit without an observed address: its PeerConnections gather on IPv4 alone. That is an OPEN
 * DEFECT too, not a declared difference. On an exit with IPv6 that carries no UDP, the cells direct-cli46u and e1e-permission-no-udp of
 * the wrapper's matrix measure it against retail. To close it: observe the IPv6 address of the exit without UDP (STUN over TCP).
 */

#ifndef mozilla_StealthExitStun_h
#define mozilla_StealthExitStun_h

#include <stdint.h>

#include <functional>

#include "mozilla/MozPromise.h"
#include "nsString.h"
#include "nsTArray.h"

class nsIProxyInfo;

namespace mozilla {

// One entry of the pref: an IPv6 literal and its port.
struct StealthExitStunServer {
  nsCString mIp;
  uint16_t mPort = 0;
};

// The servers a list asks, in the order written: only "[ipv6]:port" entries (a port from 1 to 65535, a literal that is IPv6). An
// IPv4 entry, a name, a malformed entry and an empty one are ignored, whitespace around an entry too.
nsTArray<StealthExitStunServer> StealthExitStunServersFrom(const nsACString& aList);

// The text of the pref stealthfox.network.exit_stun_servers, and the servers it lists. Any thread.
nsCString StealthExitStunServersText();
nsTArray<StealthExitStunServer> StealthExitStunServers();

// The road of the UDP of an exit: none (nothing is observed), this machine's own road, or a SOCKS5 relay.
enum class StealthExitRoad : uint8_t { None, Direct, Relay };

struct StealthExitPlan {
  StealthExitRoad mRoad = StealthExitRoad::None;
  // The relay, for StealthExitRoad::Relay: what nsIProxyInfo of the proxy says, as the pool of associations keys it.
  nsCString mHost;
  int32_t mPort = 0;
  nsCString mUser;
  nsCString mPass;
};

// What is observed for an exit: aProxy is the nsIProxyInfo of the exit, null for the direct road; aHasIPv6 the fact that the exit
// has IPv6. No IPv6, or a proxy that is not a SOCKS5 proxy measured coherent for UDP: StealthExitRoad::None.
StealthExitPlan StealthExitPlanOf(nsIProxyInfo* aProxy, bool aHasIPv6);

// The key of the exit of a plan in the deposit of StealthExitReflex.h: StealthExitKeyDirect() for the direct road, the key of the
// pool of the relay for a relay. False, and *aKey untouched, for no road.
bool StealthExitKeyOfPlan(const StealthExitPlan& aPlan, nsCString* aKey);

// Observes the exit of a plan in THIS process, asking the servers of aServers (the text of the pref) all at once. aDone is the ANSWER,
// called on the main thread, once: true when an IPv6 address was observed and kept; false when the first nICEr client makes its fifth
// transmit with none (the command waits for the first four waits of the client and no more, an event of the client, not a time of
// ours), or when every client has ended with none, or at once when there is no road or no IPv6 server in the list. The observation
// goes on after the answer, to the end of the clients, and keeps in the deposit an address that comes after a false. aEnded, if given,
// is called on the main thread when it has ended (for tests). Any thread.
void StealthExitObserveHere(const StealthExitPlan& aPlan, const nsACString& aServers, std::function<void(bool)>&& aDone,
                            std::function<void()>&& aEnded = std::function<void()>());

// Parent process, main thread: the same for the exit of the launch (aProxy is the browser-wide proxy, null for none: the fact that
// the launch has IPv6 is net::StealthLaunchExitHasIPv6) and for the exit of a context (aHasIPv6 is the `v6` of its command). The
// binding runs in the process where the ICE contexts live (see above). The promise is resolved, never rejected: with whether an
// address was observed.
RefPtr<GenericPromise> StealthObserveLaunchExit(nsIProxyInfo* aProxy);
RefPtr<GenericPromise> StealthObserveContextExit(nsIProxyInfo* aProxy, bool aHasIPv6);

// How long nICEr's STUN client takes to give up on a server that does not answer, in ms: its own schedule, computed from the values of
// its registry (the defaults when the process has none): rto, factor, number of transmits and final wait. 11100 with the defaults.
// The binding ends within it. It is only the last resort of the parent (StealthExitStunLimitGuard).
uint32_t StealthExitStunLimitMs();

// Main thread of the process that runs a binding: aOnSts runs on the socket transport service's thread AFTER the ICE globals of the
// process are made (the registry and the crypto of nICEr, which NrIceCtx::InitializeGlobals makes with the configuration of the
// prefs). They are made by Mozilla's own path: a transport handler (MediaTransportHandler::Create) of this process is asked for, and
// its init is the first thing queued on the socket transport service; aOnSts is queued behind it.
void StealthExitStunWhenIceIsReady(std::function<void()>&& aOnSts);

// What ends the wait of the parent when the process that observes never answers (a socket process that does not start or dies, a
// reply that is lost): aFire is called, on the main thread, after the limit of nICEr's client. The production guard is a timer of
// StealthExitStunLimitMs (StealthExitStunLimitGuard); a test gives its own and fires it by hand.
using StealthExitGuard = std::function<void(std::function<void()>&& aFire)>;
void StealthExitStunLimitGuard(std::function<void()>&& aFire);

// Parent process, main thread: the promise of one observation. aAsk starts it: it gets `aAnswer`, which it calls on the main thread
// with the answer of the process that observes (StealthExitObserveHere); the promise is settled with that, or with false when the
// guard fires, whichever comes first (the second is ignored). A plan with no road or no IPv6 server in aServers is settled false at
// once, aAsk is not called and the guard is not armed. Used by StealthObserveLaunchExit and StealthObserveContextExit with the request
// to the socket process or to this one.
RefPtr<GenericPromise> StealthExitObserveVia(const StealthExitPlan& aPlan, const nsACString& aServers,
                                             std::function<void(std::function<void(bool)>&& aAnswer)>&& aAsk,
                                             StealthExitGuard&& aGuard = StealthExitStunLimitGuard);

// Tests only: a peer on the loopback is a legitimate STUN server (nICEr's client refuses it, as ICE does, unless this is set).
void StealthExitStunAllowLoopbackForTests(bool aAllow);

// Tests only, from the main thread: every live client makes its next transmit now (nICEr's own forced retransmission), so a test with a
// retransmission timeout that never runs drives the transmits one by one; and every live binding ends at once, with no answer.
void StealthExitStunForceTransmitForTests();
void StealthExitStunEndAllForTests();

}  // namespace mozilla

#endif  // mozilla_StealthExitStun_h
