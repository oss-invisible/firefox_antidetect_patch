/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthConnectTarget_h
#define mozilla_net_StealthConnectTarget_h

// STEALTH-HOOK(network/doh)

#include <cstdint>
#include <functional>

#include "ARefBase.h"
#include "mozilla/RefPtr.h"
#include "nsError.h"
#include "nsIDNSService.h"
#include "nsString.h"
#include "nsTArray.h"

/*
 * The tunnel (CONNECT) of an HTTP or HTTPS proxy goes to the address the browser resolved itself.
 *
 * Behind a proxy the browser resolves every name by DoH through the proxy of the context (StealthSessionResolver.h). A SOCKS proxy
 * is sent the address the socket transport resolved. An HTTP or HTTPS proxy was sent the name instead, so the proxy resolved it with
 * its own resolver and the page's connection could end on an address the DoH answer does not have: two answers for one name. Here
 * the name is resolved before the transaction reaches a connection, the answer is kept in the connection info of the transaction, and
 * the two places where Mozilla writes the name of the origin into a CONNECT of a proxy of the session (the HTTP/1.1 request and the
 * HTTP/2 tunnel) write it from there. The HTTP/3 tunnel (Http3StreamTunnel::TryActivating) writes it too, but only a MASQUE proxy opens
 * one (nsHttpConnectionInfo::mIsHttp3ProxyConnection is true only for the proxy type "masque"), and Juggler's setBrowserProxy and
 * setContextProxy do not admit that type: no session has one, so that place is not hooked. Nothing else changes: the SNI, the certificate name, the Host header of the request inside the tunnel and the
 * origin of the connection info are the name, as Origin() says. The plain-text request through an HTTP proxy (absolute URI) is not
 * a CONNECT and is not touched.
 *
 * The DoH server itself (a connection info of a TRR service channel) is not resolved by DoH, it would wait for itself: its CONNECT
 * goes to network.trr.bootstrapAddr when that is set (TRRService::MaybeBootstrap), and names the server otherwise, as before.
 */

namespace mozilla::net {

class Http2StreamTunnel;
class nsAHttpTransaction;
class nsHttpConnectionInfo;
class nsHttpConnectionMgr;
class nsHttpTransaction;
class SpeculativeTransaction;

enum class StealthConnectState : uint8_t {
  kNone,       // nobody asked yet
  kResolving,  // the lookup is on its way, the transaction waits
  kDone,       // asked and settled: mHost is the literal, or empty when the CONNECT names the origin
};

// What a connection info keeps of the lookup (nsHttpConnectionInfo::StealthConnectLiteralOf). Read and written on the socket
// thread, in the process that owns the connection manager. It is not part of the hash key and not serialized: a connection info
// made in the other process, or by a clone, starts at kNone and is settled before its transaction is dispatched.
struct StealthConnectLiteral {
  StealthConnectState mState = StealthConnectState::kNone;
  // The address as Origin() would hold it: IPv4 dotted, IPv6 without brackets. Empty = the CONNECT names the origin.
  nsCString mHost;
  // The transactions held while the lookup runs, every one of them, in the order they came. They are nsHttpTransaction, held by their
  // ARefBase (this header cannot see the class). The end of the lookup takes the list and gives each its answer, once.
  nsTArray<RefPtr<ARefBase>> mWaiters;
  // The speculative connections held for the same lookup (a speculative transaction is no ARefBase): each is a function that gets the
  // answer of the lookup and repeats the connection, or lets it drop. Taken and answered with the transactions.
  nsTArray<std::function<void(nsresult)>> mSpeculative;
};

// Pure. True when aHost is an IPv4 or IPv6 literal (no brackets): such an origin has no name to resolve.
bool StealthConnectIsLiteral(const nsACString& aHost);

// Pure. True when a CONNECT of aCi must name a resolved address: it goes through an HTTP or HTTPS proxy, it is a tunnel, it is
// not the wildcard connection info of an HTTP/2 proxy, it is not the connection info of an HTTP/3 origin (connect-udp has its own
// routed host), and the origin is a name. (A connection info of a MASQUE proxy would pass this test, but a session has no such proxy.)
bool StealthConnectNeedsTarget(nsHttpConnectionInfo* aCi);

// Pure. The flags of the lookup of the origin: those DnsAndConnectSocket::SetupDnsFlags gives the lookup of a host from the same
// transaction caps (refresh, family, TRR mode of the transaction) and the same RESOLVE_IGNORE_SOCKS_DNS. aCaps are the transaction's.
nsIDNSService::DNSFlags StealthConnectDnsFlags(uint32_t aCaps, bool aIPv4Disabled, bool aIPv6Disabled);

// Pure. The host as an authority writes it: an IPv6 literal between brackets (without its zone, as NS_GenerateHostPort writes it),
// anything else as it is.
nsCString StealthConnectAuthorityHost(const nsACString& aHost);

// Pure. The literal the CONNECT of the DoH server names, from the answer of TRRService::MaybeBootstrap (aFound, aBootstrap: the value
// of network.trr.bootstrapAddr): the address when the service has one for the server and it is an address, empty otherwise.
nsCString StealthConnectTrrLiteral(bool aFound, const nsACString& aBootstrap);

// Gives the connection info its literal (empty: the CONNECT names the origin) and the state kDone.
void StealthConnectSettle(nsHttpConnectionInfo* aCi, const nsACString& aLiteral);

// Settles the connection info of a DoH server connection with network.trr.bootstrapAddr when the service has it for the server,
// with nothing otherwise. No lookup. Returns true when a literal was found.
bool StealthConnectSettleTrrServer(nsHttpConnectionInfo* aCi);

// Starts the lookup of the origin of aCi, with the attributes of the connection info and StealthConnectDnsFlags(aCaps, ...). When
// it ends aDone runs, on the thread that called this: with NS_OK once the literal is in the connection info (state kDone), with the
// error of the lookup otherwise (state back to kNone). An error from this function means the lookup did not start and aDone will
// not run.
nsresult StealthConnectResolve(nsHttpConnectionInfo* aCi, uint32_t aCaps, std::function<void(nsresult)>&& aDone);

// Puts aTrans (an nsHttpTransaction) on the list of those waiting for the lookup of aTarget. Returns the length of the list.
size_t StealthConnectHold(StealthConnectLiteral& aTarget, ARefBase* aTrans);

// The lookup of aCi is over with aStatus (NS_OK: the literal is in aCi). Takes the list of waiting transactions and gives every one
// its answer once: on success aResume(transaction) and, when it fails, aClose(transaction, that error); on failure of the lookup
// aClose(transaction, aStatus). Then every held speculative connection is given aStatus. The lists are empty afterwards.
void StealthConnectFinish(nsHttpConnectionInfo* aCi, nsresult aStatus, const std::function<nsresult(ARefBase*)>& aResume,
                          const std::function<void(ARefBase*, nsresult)>& aClose);

// nsHttpConnectionInfo::Clone: a clone made after the lookup is over keeps its literal (a transaction that is told to leave HTTP/2
// replaces its connection info by a clone). A lookup that is still running stays with the original.
void StealthConnectCarryLiteral(const nsHttpConnectionInfo* aFrom, nsHttpConnectionInfo* aTo);

// nsHttpConnectionMgr::ProcessNewTransaction, first statement. True: the transaction is held until the origin of its CONNECT is
// resolved; the manager gets it again (ProcessNewTransaction) when the lookup is over, or the transaction is closed with the error.
bool StealthConnectTargetPending(nsHttpConnectionMgr* aMgr, nsHttpTransaction* aTrans);

// nsHttpConnectionMgr::DoSpeculativeConnectionInternal, first statement. A speculative connection that would CONNECT to a name takes
// the way of a transaction: with no literal yet the origin is resolved (StealthConnectResolve: the attributes and the flags of the
// connection) and the connection is made again when the lookup is over, through the public DoSpeculativeConnection with the same
// arguments, the way SpeculativeTransaction::OnHTTPSRRAvailable repeats it (SpeculativeTransaction.cpp:61). A lookup that fails lets the
// speculative connection drop. True: the connection is held, the caller returns. False: it goes on now (the literal is there, or none
// is needed, or it is the DoH server, whose literal is settled here from the pref).
bool StealthConnectSpeculationPending(nsHttpConnectionMgr* aMgr, SpeculativeTransaction* aTrans, bool aFetchHTTPSRR);

// The same for a connection info: aResume(status) runs when the lookup is over (at once, with the result of the call, if the lookup
// could not start); aOnLookupEnd(status) is what the lookup does when it ends (the caller's StealthConnectFinish). True: held.
bool StealthConnectHoldSpeculation(nsHttpConnectionInfo* aCi, uint32_t aCaps, std::function<void(nsresult)>&& aResume,
                                   const std::function<void(nsresult)>& aOnLookupEnd);

// The host a CONNECT names, in place of the origin Mozilla writes. aOrigin is Mozilla's expression, returned as it is when the
// connection info has no literal. The returned text lives as long as the connection info (the transaction holds it).
// An IPv6 literal is returned without brackets, as Origin() would be: NS_GenerateHostPort brackets it.
const char* StealthConnectHostOf(nsHttpConnectionInfo* aCi, const char* aOrigin);
const char* StealthConnectHost(nsAHttpTransaction* aTrans, const char* aOrigin);
// The HTTP/2 tunnel writes ":authority" by hand (Mozilla joins the origin, ":" and the port): the host is returned as an authority
// writes it (RFC 3986): the literal we put, an IPv6 address between brackets. The origin of a connection info with no literal is returned
// as Mozilla's expression gives it, without brackets.
nsCString StealthConnectHost(Http2StreamTunnel* aStream, const nsACString& aOrigin);
nsCString StealthConnectAuthorityOf(nsHttpConnectionInfo* aCi, const nsACString& aOrigin);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthConnectTarget_h
