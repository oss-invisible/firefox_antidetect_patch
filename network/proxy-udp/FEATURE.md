# network/proxy-udp

Category: other, spoof
Prefs: none
Test: gtest StealthPcProxyConfig.*, StealthTcpProxyRoad.*, StealthPcUdpProxyKinds.*, StealthUdpProxyBirth.*, StealthNrSocketBirth.*, StealthPcSocketOfTheParent.* (dom/media/webrtc/transport/test/gtest; the last one is the socket the parent makes for a content process: a context never told and a blocked road send nothing, a SOCKS5 road sends through the relay and nowhere else, and the socket has the declared address of fingerprint/webrtc/declared-network and no other), StealthSessionUdpProxy.* (netwerk/test/gtest/TestStealthSocksCredentials.cpp); TestStealthLookupLoadInfo.* (netwerk/test/gtest/TestStealthLookupLoadInfo.cpp, the load info a lookup takes is not the next one's, the stand-in channel is made from it and the dropped one is never opened), and TestStealthTRRContext.* (network/doh) for the origin attributes; StealthHttp3Socks.*, StealthNsProxyInfoKinds.*, StealthSocksUdpLayer.* (netwerk/test/gtest/TestStealthHttp3Socks.cpp, the HTTP/3 truth tables and the layer of an HTTP/3 socket, each with its control); the node tests the_udp_of_a_socks5_proxy_is_a_flag_of_its_proxy_info, the_flag_of_the_coherent_udp_has_a_bit_of_its_own, a_peer_connection_of_a_torn_down_window_keeps_its_proxy_config, a_tcp_socket_of_a_peer_connection_is_refused_when_its_proxy_lookup_fails, the_ice_name_is_resolved_in_the_context_of_the_peer_connection (the last three assert the only entry; the second of them also asserts that the channel the swap drops is never opened and that both lookups swap through one function), and every_socket_of_a_peer_connection_is_born_on_a_known_road (a census of the branches of `NrSocketBase::CreateSocket`: each makes a socket on a road a test proves, and a branch that appears, disappears or changes is noticed); the e2e of invisible_playwright (srflx through the relay, proxy without UDP, the candidate pool, two connections of two processes, TURN over TCP per context, two contexts, HTTP/3); StealthPcUdpRoadDeclared.* (dom/media/webrtc/transport/test/gtest/TestStealthPcUdpRoadDeclared.cpp: the kind of the road is known at the birth of the PeerConnection and equals the kind the lookup makes of the same nsIProxyInfo, in every case, and a road that is not declared is asked and stays Resolving until the lookup answers); node `juggler/tests/the_udp_road_is_declared_where_juggler_decides_it.test.mjs` (the road is declared with the nsIProxyInfo the filter gives a channel to stun.invalid, bypass judged on that name, for the launch and for every context, and the commands answer after the declaration)

## What it does

Behind a SOCKS5 proxy the UDP of WebRTC (STUN, TURN) and of HTTP/3 leaves through the proxy's UDP relay, or does not leave,
and never goes out from the machine's own address. A browser with no proxy is a plain Firefox: nothing here changes it.

Only a SOCKS5 proxy the session measured coherent carries UDP: the core says it in the proxy it declares (`udp`: 'coherent', 'no' or
'unmeasured'), and the Juggler turns it into one flag of the nsIProxyInfo it builds, `nsIProxyInfo::CARRIES_COHERENT_UDP` (1 << 2;
`SessionRoute.udpFlagFor`: SOCKS5 and 'coherent' only). A "socks" proxy without it, SOCKS4 and HTTP are a router that drops: UDP goes
nowhere, never direct. HTTP/3 behind a SOCKS5 road is decided by one predicate born from that flag, so a page and the DoH channel say the
same: with the flag HTTP/3 is used, without it HTTP/3 is not allowed for anybody and the page reads h2 as behind a proxy in a retail Firefox.

The proxy is the one of the document, found by the same lookup Firefox uses for its TCP (ProxyConfigLookup, with the load
info of the page, so the filters of the Juggler answer for the context of the page). The load info is state of ours
(netwerk/ipc/StealthDocumentChannel): the caller sets it on the statement before `ProxyConfigLookup::Create` (`StealthSetLookupLoadInfo`,
"pending"), the first statement of `Create` takes it (`StealthEnterLookupLoadInfo`: pending becomes "active"), and it is read only by that
one call, so a lookup never sees the load info of another; no Mozilla signature carries it. After Mozilla made the stand-in channel of the
lookup, `StealthSwapLookupChannel` replaces it with the channel of the load info when the lookup has one; the channel Mozilla made is a
stand-in nobody opened and nobody opens. `PcUdpProxy` (netwerk/socket/StealthPcUdpProxy) keeps the answer for one PeerConnection, or for
one socket of a context: no proxy (direct), SOCKS5, or a proxy that carries no UDP (blocked). A lookup that fails, or cannot be put, is
blocked: it never opens a road around the proxy.

The TCP sockets of a PeerConnection follow the same rule. At the end of `WebrtcTCPSocket::OnProxyAvailable` Mozilla opens the socket plain when the
lookup failed or gave a proxy of a type it does not know; `StealthTcpDirectRefused` (StealthIceResolverContext.cpp) closes it
instead: only the answer "no proxy" opens a plain socket. And a PeerConnection always has a proxy config: Mozilla's
`GetProxyConfig` returns none for a window that was torn down (a detached iframe, a closed popup), and a PeerConnection with no
config has plain sockets and a resolver in the default context. `StealthProxyConfigOf` keeps Mozilla's config when there is one
and otherwise builds it from the principal of the window; when that cannot be done the proxy is forced.

The UDP is decided where a socket is born, and every socket of a PeerConnection is born in the parent process. There are two births:

- A PeerConnection of the parent: `NrSocket::create` pushes the SOCKS UDP layer (netwerk/socket/nsSOCKSUDPIOLayer) when the proxy is
  SOCKS5, with `StealthUdpProxyAttachRefused`, and binds with `StealthPRBind`; the declared-address layer of
  fingerprint/webrtc/declared-network comes after, on top of it.
- A PeerConnection of a content process: the socket is the parent's `nsUDPSocket`, asked for over PUDPSocket. The content sends
  `StealthContext(userContextId)` before the Bind (only on a socket with the STUN filter), `UDPSocketParent` marks the socket of a content
  process with it (`StealthUdpSocketOfContent`, `nsIUDPSocket::setStealthPcContext`), and `nsUDPSocket::InitWithAddress` puts the declared-address
  layer and then the road of the context on the new socket (`StealthSocksUdpLayerFailed`, which calls `StealthPcSocketLayersFailed`). The
  SOCKS UDP layer goes right above the native socket, so the address layer stays on top: it sees the declared address and the bind, the
  layer below sees the wildcard. A socket whose context was never told is Blocked.

The layer returns at once: the association (resolve, connect, greeting, auth, UDP ASSOCIATE) is made afterwards on the socket thread, the first
datagrams are held (16 at most) and sent when it is ready, so a candidate is not late. The layer is pushed before the bind (an
AF_INET6 socket is made dual-stack, which a bound one cannot be) and the socket takes its road, an association of the pool
included, only once it is born: after a bind that worked (`StealthBindAndBear` in `NrSocket::create`, `nsSOCKSUDPIOLayerSocketBorn`
after the `PR_Bind` of `nsUDPSocket`). A port the system refuses (in use, or a range Windows keeps for itself) is a socket that is
never born and takes nothing, so the socket born after a run of refused ports finds the ready associations. A proxy without UDP is a router that
drops: what is sent goes nowhere and nothing is received. Datagrams to loopback go direct in every state.

The SOCKS5 connections of Necko tell the layer's pool the proxy (nsSOCKSIOLayer, `nsSOCKSUDPIOLayerWarm`), so an association is warm when
the first socket asks for it, and every socket of a PeerConnection is in the same process as the pool. TURN over TCP and the lookup of
`ProxyConfigLookup` swap their channel through one function (`StealthSwapChannelOfLoadInfo`, netwerk/ipc/StealthDocumentChannel), which
only makes the channel of the load info (`StealthNewChannelOfLoadInfo`) and replaces the old one in the caller's pointer.

HTTP/3 through SOCKS5: `StealthRoadCarriesHttp3` (StealthHttp3Socks.cpp) is the one predicate. For a SOCKS5 proxy it is true only with
`CARRIES_COHERENT_UDP`; for any other proxy, direct or none, it returns Mozilla's answer. On a road that carries UDP the h3 Alt-Svc is kept, the
host name is resolved (QUIC needs the address) and the socket carries the proxy. On a road with no UDP HTTP/3 is not allowed: the h3 Alt-Svc is
ignored, the mapping and the DoH channel (`NS_HTTP_DISALLOW_HTTP3`) go Mozilla's path for "HTTP/3 not allowed", and no QUIC attempt is made, so
nothing waits for a lost handshake before the answer comes over h2. A SOCKS5 connection that is not HTTP/3 never reaches the UDP socket; if
a UDP socket of a SOCKS5 connection is opened without the flag it fails (`StealthSocksProxyOfUdpSocketFailed`) instead of leaving direct (how that failure reaches a Happy Eyeballs attempt: network/ipv6-literal).
The drop of the datagrams of a road with no UDP stays for WebRTC. neqo's own I/O
writes on the OS handle and would never reach the layer, so a SOCKS5 connection uses Firefox's own NSPR path
(`Http3Session::Init`, `mUseNSPRForIO`) and `nsUDPSocket::GetFileDescriptor` gives -1 for a socket that has the layer: nothing can
write on its handle by another road. An IPv6 destination goes through an IPv4 relay (the family that counts is the socket's; RFC 1928
allows a destination of any family), and a plain socket asked whether the layer failed answers no. An association that cannot
start (no socket transport service) is not a refusal of the proxy: it does not tell the pool, which would take the lock the caller
holds. The proxy of a PeerConnection is the context's, not the page address's: the lookup asks about a public https address with the
document's load info (a socket of a content process: with a null principal of its context), so a page on the loopback, a `file:`, a
`data:` or a document with no address follows the context's proxy.

The kind of a PeerConnection's road is known when the PeerConnection is born (netwerk/socket/StealthPcUdpRoad). It is decided where Juggler
decides the proxy of a road: `Browser.setBrowserProxy` and `Browser.setNoBrowserProxy` for the launch (the road of context 0 and of every
context with no proxy of its own), and `setProxy` of a context that has a proxy of its own. The answer is the one the lookup above gave:
the record that applies to `stun.invalid` (its bypass list judged on that name, as the lookup judged it), as the same nsIProxyInfo the
filter gives a channel (`newProxyInfoFor`), or no record, which is no proxy while `network.proxy.type` is the engine's own 0. The parent
makes the kind of it with the same `PcUdpProxy::KindFor` and keeps it in a table of the parent (`StealthPcUdpRoadKeep`) before the command
answers (`StealthPcUdpRoadDeclare`, a promise already resolved and never rejected, in one `Promise.all` with the confirmation of the DoH of
the road). A socket born after it takes the entry of its context, else the entry of the launch (`StealthPcUdpRoadOf`), so its kind is
never Resolving.

The fallback: a road whose proxy does not come as a record (no record while `network.proxy.type` is not 0: the system's settings, a PAC,
a manual list, WPAD) has no entry. Its socket asks the lookup above (`PcUdpProxy::Lookup` for a PeerConnection of the parent,
`LookupForContext` for a socket of a content process) and holds what it sends until the answer, never for a time.

## Hooks in Mozilla files

Every hook is one line with the marker, in a form of the contract; the explanations are here and next to our functions.

- `dom/media/webrtc/jsapi/PeerConnectionImpl.cpp`: Mozilla's initializer inside one call of `StealthProxyConfigOf` (network/doh, StealthIceResolverContext.h),
  `auto proxyConfig = StealthProxyConfigOf(mWindow.get(), mForceProxy, GetProxyConfig());` (a wrap of the expression: the window and the flag are the
  PeerConnection's private fields, passed in front of Mozilla's expression), and one include in a block of ours.
- `dom/media/webrtc/transport/ipc/WebrtcTCPSocket.{h,cpp}`: Mozilla's `OpenWithHttpProxy` and `AsyncResolve` are as Mozilla wrote them. Three anchors call into
  `ipc/StealthWebrtcTcpSocket.h` through its one friend (`StealthWebrtcTcpSocketAccess`, a `friend struct` line in the class). In `DoProxyConfigLookup`, after Mozilla's check of the
  channel it made, `if (StealthSwapTcpLookupChannel(this, channel, &rv)) return rv;` swaps it for the channel of the load info of the document (`StealthSwapChannelOfLoadInfo`,
  with the proxy flags the lookup is asked with, computed inside the friend): the proxy filters see the context of the page and not context 0, and the channel Mozilla made is never opened.
  At the end of `OnProxyAvailable`, after the dispatch on the proxy type, `if (StealthTcpSocketRefusesDirect(this, aResult, aProxyinfo)) return NS_OK;` (a failed lookup or an unknown
  type is refused, only "no proxy" opens the socket plain; a guard on top would have to copy the list of proxy types). In `OpenWithoutHttpProxy`, after Mozilla parsed the
  local address, `StealthTcpSocketBorn(this, &prAddr);` (the name context of the transport and the wildcard bind address; marker of fingerprint/webrtc/declared-network).
- `dom/media/webrtc/transport/nr_socket_proxy_config.{h,cpp}`: `UdpProxy()` and the member `mStealthUdpProxy` (the last line of the `Private` block: the aggregate initialisation
  needs `mProxyConfig` first, a declared exception), and the lookup started where the `Private` is made: Mozilla's `new Private({aProxyConfig})` inside
  `net::StealthPcUdpProxyOf(aProxyConfig, <it>)` in the initialiser of `mPrivate` (a wrap of the expression, netwerk/socket; it starts the lookup on the new `Private`
  and hands it back, and the lookup has to start before the first socket of the gather asks for the proxy).
- `dom/media/webrtc/transport/nr_socket_prsock.{h,cpp}`: the NrSocket has the proxy config of its PeerConnection (the member `mProxyConfig`). In `CreateSocket`
  Mozilla's `new NrSocket()` of the parent branch is `new StealthNrSocket(config)`, the class of fingerprint/webrtc/declared-network, whose constructor sets
  it, and in the content branch `StealthNotePcSocketContext(config);` comes before `new NrUdpSocketIpc()` (the context that goes to the parent with the socket).
  `StealthUdpProxyAttachRefused(fd_, mProxyConfig)` in `create` right after the socket is opened (the layer is pushed before options and bind; a refused layer is
  R_INTERNAL: the socket must not exist), and `StealthPRBind` for Mozilla's `PR_Bind` (a call wrap: the bind with its test seam, and the birth of the socket after
  a bind that worked).
- `netwerk/base/nsUDPSocket.{h,cpp}`: the include of `nsIProxyInfo.h`, the declarations of `SetSocksProxy` and `SetStealthPcContext` (the overrides of the methods of
  `nsIUDPSocket`), the members `mSocksProxy` and `mStealthPcContext`, and the three hooks of `InitWithAddress` and `GetFileDescriptor`, calls into
  `nsSOCKSUDPIOLayer.h` with the fields of the socket (`StealthSocksUdpLayerFailed` after the open, `StealthSocksUdpBorn` after the bind,
  `StealthSocksUdpHasNoHandle` after the assertion of `GetFileDescriptor`). The two setters are defined in `netwerk/socket/StealthPcUdpProxy.cpp`;
  `StealthHttp3Socks.cpp` calls `setSocksProxy` on the socket `HttpConnectionUDP::Init` creates (outside a tunnel the socket of an HTTP/3 connection is the
  engine's own `nsUDPSocket`). `nsIProxyInfo.idl`: the flag `CARRIES_COHERENT_UDP`, a value of ours in a slot of Mozilla's numbered space (a declared exception:
  the Juggler reads it by name; the node test the_flag_of_the_coherent_udp_has_a_bit_of_its_own fails if another constant takes the bit).
- `netwerk/base/nsIUDPSocket.idl`: the forward declaration of `nsIProxyInfo` and the `[noscript]` methods `setSocksProxy` and `setStealthPcContext`. They are methods
  of the interface because `nsIUDPSocket` has a second implementer, `Http3ConnectUDPStream`, which answers `NS_ERROR_NOT_IMPLEMENTED` to both: the caller needs
  no cast to the class of the socket.
- `dom/network/PUDPSocket.ipdl`, `UDPSocketChild.cpp`, `UDPSocketParent.{h,cpp}`: the message `StealthContext(uint32_t userContextId)`, sent by the content before
  the Bind of a socket with the STUN filter (`StealthPcSocketContextSend`), its receiver `RecvStealthContext` with the field `mStealthContext`, and
  `StealthUdpSocketOfContent` on the new socket.
- `netwerk/protocol/http/{AlternateServices,DnsAndConnectSocket,Http3Session,HttpBaseChannel,HttpConnectionUDP}.cpp`: the HTTP/3 gates, each a call into `StealthHttp3Socks.h` with
  Mozilla's expression as an argument (`StealthProxyAllowsHttp3`, `StealthHttp3ThroughSocks5`, `StealthSocksResolvesHost`, `StealthUseNsprForSocksUdp`,
  `StealthSocksProxyIsHttp3Capable`, each reading `StealthRoadCarriesHttp3` instead of the proxy type) or an anchor in `InitCommon` after the TRR block
  (`StealthSocksProxyOfUdpSocketFailed`). The two places where Mozilla decides HTTP/3 for the DoH server read the same predicate:
  `TRRServiceBase::CreateConnInfoHelper` (`http3Allowed`, netwerk/dns/TRRServiceBase.cpp) and `TRRServiceChannel::SetupTransaction`
  (`NS_HTTP_DISALLOW_HTTP3`, through `StealthRoadBlocksHttp3`, its negation).
- `netwerk/socket/nsSOCKSIOLayer.cpp`: one call that warms the pool (`nsSOCKSUDPIOLayerWarm`, which judges the version and the flag of the proxy itself); and the include block of ours.
- `netwerk/ipc/ProxyConfigLookup.cpp`: `StealthEnterLookupLoadInfo();` as the first statement of `Create` and, after Mozilla's channel creation in `DoProxyResolve`,
  `if (StealthSwapLookupChannel(mURI, mProxyResolveFlags, channel, &rv)) return rv;`, with the include of our header in a block of ours. `ProxyConfigLookup.h` is Mozilla's.
- `moz.build` of netwerk/ipc, netwerk/socket, netwerk/protocol/http: our sources and headers, one line each after the closing bracket (`StealthDocumentChannel.{h,cpp}` in
  netwerk/ipc; `StealthPcUdpProxy` and `StealthPcUdpRoad` in netwerk/socket).

## Our own files

- `netwerk/socket/nsSOCKSUDPIOLayer.{h,cpp}` (the layer, its pool, and the three functions of the socket; the identity of the pool of a SOCKS5 proxy is the struct
  `PcUdpSocks5Info` itself, host, port, user and password, in memory only and never logged), `netwerk/socket/StealthPcUdpProxy.{h,cpp}` (the proxy of a
  PeerConnection, that struct, `StealthIsSocks5`, `nsUDPSocket::SetSocksProxy` and `SetStealthPcContext`, the lookup of `NrSocketProxyConfig`, the context of the
  content's socket from the message to the socket), `netwerk/socket/StealthPcUdpRoad.{h,cpp}` (the table of the roads Juggler declared),
  `netwerk/ipc/StealthDocumentChannel.{h,cpp}` (the channel of a document's load info), `dom/media/webrtc/transport/nr_stealth_proxy_udp.h` (the rule at the birth
  of a socket), `dom/media/webrtc/transport/ipc/StealthWebrtcTcpSocket.h` (the three functions of the TCP socket and their friend),
  `netwerk/protocol/http/StealthHttp3Socks.{h,cpp}` (HTTP/3 through SOCKS5).

- `netwerk/test/gtest/stealth.build`, the list of the gtests of the engine's own network code (the SOCKS5 UDP layer and its pool, the DoH context, the session
  resolver, the IPv6 literal rule and the others). One line of Mozilla's `netwerk/test/gtest/moz.build` includes it, so a new test of the network line adds a
  line there and none in a file of Mozilla.

## Copies of Mozilla code

- `STEALTH-MIRROR(webrtc-tcp-proxy-channel)`: `StealthNewChannelOfLoadInfo` (netwerk/ipc/StealthDocumentChannel.cpp) makes the channel
  as `WebrtcTCPSocket::OpenWithHttpProxy` does (load info from the arguments, the same security flags and content policy type). It cannot be
  Mozilla's function: that one builds the channel of a TURN server and opens a CONNECT, this one makes a channel for a lookup.

## Shape

chosen: hooks=62 files=28 removed=11 conflicts=0; keep setSocksProxy out of nsIUDPSocket.idl and cast to nsUDPSocket in our code: hooks=67 files=31 removed=12 conflicts=0; our proxy config written into NrSocket through a friend: hooks=70 files=32 removed=12 conflicts=0; why the cast is not safe by type, and the `new` line of the parent branch makes our class without a friend.

The first other shape drops the two lines of netwerk/base/nsIUDPSocket.idl and declares the method on nsUDPSocket only. nsIUDPSocket has a
second implementation in Firefox, Http3ConnectUDPStream (netwerk/protocol/http/Http3ConnectUDPStream.h), and HttpConnectionUDP::InitCommon
holds the socket as nsIUDPSocket: a static_cast to nsUDPSocket is right only while no caller reaches it with the tunnel stream. The
`new` line of the parent branch of `NrSocketBase::CreateSocket` is shared with fingerprint/webrtc/declared-network: its class takes the proxy
config in its constructor.
