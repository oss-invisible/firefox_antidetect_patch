/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthTunnelSpeculation_h
#define mozilla_net_StealthTunnelSpeculation_h

// STEALTH-HOOK(network/doh)

#include <cstdint>

#include "SpeculativeTransaction.h"
#include "mozilla/AlreadyAddRefed.h"
#include "mozilla/UniquePtr.h"
#include "nsError.h"
#include "nsString.h"

/*
 * The speculative connection through an HTTP or HTTPS proxy that CONNECTs and handshakes with the site, as the connection a retail
 * Firefox makes ahead of the request does.
 *
 * Mozilla gives the connection a speculative transaction opens to the proxy no CONNECT: DnsAndConnectSocket::SetupConn drives a null
 * transaction to finish the handshake only when the connection info does not use CONNECT ("the NullHttpTransaction does not know how to
 * drive Connect"), and puts the connection in the pool otherwise. A null transaction cannot: its WriteSegments closes at once
 * (NullHttpTransaction.cpp), so the answer of the proxy is never read. Behind a proxy the site saw nothing before the request, where it
 * sees an accept and a ClientHello from a browser with no proxy.
 *
 * StealthTunnelSpeculation is that transaction. The guard of the speculative connection (StealthConnectSpeculationPending) gives it to
 * the manager in place of the plain SpeculativeTransaction once the origin of the tunnel is known (the literal of StealthConnectTarget.h,
 * or none when the URL has an address), with the same connection info, callbacks, caps and limits, and it is made once: what the guard
 * is given again is it. DnsAndConnectSocket::SetupConn then drives it as a null transaction, in one place: the branch of the idle connections, where
 * StealthTunnelDrivesConnect says so in place of Mozilla's `FirstHopSSL() && !UsingConnect()` (FirstHopSSL is false for a tunnel to a
 * plain-text origin, and UsingConnect is true for every tunnel; the connection is put in the idle list first, as Mozilla puts it, and
 * a transaction of the page that is queued takes it there, as it does today). nsHttpConnection does the rest as for any transaction:
 * it writes the CONNECT from the request head (MakeConnectString names the literal the same hook gives it), and when the proxy
 * answers it calls WriteSegments, which here reads the head of that answer and gives it to the connection (OnHeadersAvailable ->
 * HandleTunnelResponse: the state of the tunnel, the TLS handshake with the site on the same socket, or on the TLS layer of an HTTPS
 * proxy). From the 200 on the transaction is a null one: the handshake ends, ReadSegments closes it and the connection goes to the
 * pool, where the request that follows finds it by its hash key. An answer other than 200 closes the transaction with the error
 * Mozilla gives a CONNECT refused (HttpProxyResponseToErrorCode, as TRRServiceChannel does for a transaction with no channel): the
 * speculative connection fails in silence, as one does.
 *
 * The request head is that of a null transaction (NullHttpTransaction::RequestHead), and the CONNECT carries the Proxy-Authorization of
 * the proxy info (nsHttpConnectionInfo::ProxyAuthorizationHeader) when the first CONNECT of a request of Mozilla's does. For an https proxy
 * that is every CONNECT: the channel sets the header from the proxy info before the first one (nsHttpChannelAuthProvider::
 * SetAuthorizationHeader). An http proxy is given the header after a 407, from the auth cache, so no CONNECT of a retail Firefox carries
 * it first, and for an http proxy with credentials there is no StealthTunnelSpeculation (StealthTunnelSpeculationFor): the speculative
 * connection stays Mozilla's, which sends no CONNECT behind a tunnel.
 * One CONNECT of an http proxy is not left without the header: the one to the DoH server (the connection info of the TRR service
 * channel, nsHttpConnectionInfo::GetIsTrrServiceChannel). The request of the DoH server has no authentication provider to answer a 407
 * (TRRServiceChannel), so it sends the Proxy-Authorization of its proxy info with its CONNECT up front, for a proxy of any type
 * (TRRServiceChannel::BeginConnect), and the connection ahead of it (StealthWarmTheDoHOfAContext, netwerk/dns/StealthTRRWarm.h) is that
 * request's CONNECT made sooner: it carries the same header (RequestHead), or the proxy of a context with credentials would answer it 407
 * and the lookup would open its own tunnel after all.
 *
 * Not done here: an HTTPS proxy that answers h2 takes the tunnel of a request as a stream (Http2StreamTunnel), and no transaction that
 * is not an nsHttpTransaction opens one (nsHttpConnection::AddTransaction); there the connection to the proxy is made and warmed, and
 * the transaction is reset (nsHttpConnection::StartSpdy, ResetTransaction).
 */

namespace mozilla::net {

class nsHttpConnectionInfo;
class nsHttpRequestHead;
class nsHttpResponseHead;

// c0ad2379-11c4-4010-9a0c-041d67225795
#define STEALTHTUNNELSPECULATION_IID \
  {0xc0ad2379, 0x11c4, 0x4010, {0x9a, 0x0c, 0x04, 0x1d, 0x67, 0x22, 0x57, 0x95}}

// The head of the answer of a proxy to a CONNECT, read from the bytes the socket gives, as nsHttpTransaction reads the head of any answer
// (ParseHead and ParseLineSegment): the status line (nsHttpResponseHead::ParseStatusLine) and the header lines
// (nsHttpResponseHead::ParseHeaderLine), up to the empty line; an interim answer (1xx but 101) is dropped and the next one is read. No
// socket, no connection: bytes in, a head out.
class StealthTunnelHeadReader {
 public:
  // aMaxBytes: the most the head may hold (network.http.max_response_header_size), the same limit the transaction gives it.
  explicit StealthTunnelHeadReader(uint32_t aMaxBytes);
  ~StealthTunnelHeadReader();

  // Takes the bytes of the answer. *aConsumed is how many of them belong to the head: all of them while the head is not whole, up to and
  // including the empty line when it is (the rest is what follows the head and is the caller's). NS_OK: more is wanted or Done(); an
  // error: the answer is no HTTP head (it does not begin with HTTP/, the status line or a header line does not parse, or it is longer
  // than aMaxBytes) and the connection to the proxy is not to be used.
  nsresult Feed(const char* aData, uint32_t aCount, uint32_t* aConsumed);

  bool Done() const { return mDone; }
  // The head once Done(); null before the first byte.
  nsHttpResponseHead* Head() const { return mHead.get(); }
  // Forgets what was read: the connection asked for another answer (the reset of HandleTunnelResponse).
  void Reset();

 private:
  uint32_t mMaxBytes;
  uint32_t mBytes = 0;
  bool mHaveStatusLine = false;
  bool mDone = false;
  nsCString mLine;
  UniquePtr<nsHttpResponseHead> mHead;
};

enum class StealthTunnelPhase : uint8_t {
  kAwaitingHead,  // the CONNECT is written or on its way: WriteSegments reads the answer of the proxy
  kUp,            // the proxy said 200: a null transaction from here
  kRefused,       // the proxy said something else, or no HTTP: the transaction is closed with its error
};

class StealthTunnelSpeculation final : public SpeculativeTransaction {
 public:
  NS_DECL_ISUPPORTS_INHERITED
  NS_INLINE_DECL_STATIC_IID(STEALTHTUNNELSPECULATION_IID)

  // The arguments of the speculative transaction it stands for (SpeculativeTransaction.h): aCaps are its Caps(), which already hold what
  // the manager added.
  StealthTunnelSpeculation(nsHttpConnectionInfo* aConnInfo, nsIInterfaceRequestor* aCallbacks, uint32_t aCaps);

  // The answer of the proxy to the CONNECT while the tunnel is not up; a null transaction after.
  nsresult WriteSegments(nsAHttpSegmentWriter* aWriter, uint32_t aCount, uint32_t* aCountWritten) override;

  // The head of a null transaction, and for the connection to the DoH server, and for an https proxy, the Proxy-Authorization of its proxy info.
  const nsHttpRequestHead* RequestHead() override;

  StealthTunnelPhase Phase() const { return mPhase; }

 private:
  ~StealthTunnelSpeculation() override;

  StealthTunnelPhase mPhase = StealthTunnelPhase::kAwaitingHead;
  StealthTunnelHeadReader mHead;
  bool mProxyAuthorizationSeeded = false;
};

// Pure. The speculative transaction that stands for aTrans, or null when aTrans stays what it is: it is already a StealthTunnelSpeculation
// (the one birth), it is the transaction of a fallback, or its connection info is not the tunnel of an HTTP or HTTPS proxy of the
// session: StealthSpeculativeProxyConnects says the proxy is the exit of a speculative connection (not direct, not MASQUE), and the
// connection info says it is an HTTP or HTTPS proxy that CONNECTs (UsingHttpProxy, UsingConnect), not the wildcard of an HTTP/2 proxy and
// no HTTP/3 origin. Never for no proxy, a SOCKS proxy or a plain-text origin that is not tunnelled (behind a proxy of the session every origin is),
// and never for an http proxy whose proxy info holds credentials, unless the connection is the DoH server's (see above). The new transaction has the connection
// info, the callbacks, the caps, the limit of parallel connections, ignoreIdle and allow1918 of aTrans.
already_AddRefed<SpeculativeTransaction> StealthTunnelSpeculationFor(SpeculativeTransaction* aTrans);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthTunnelSpeculation_h
