# network/ipv6-literal

Category: other
Prefs: none (the fact is the exit's, per context: the launch's declaration v4=...;v6=0|1 of STEALTHFOX_WEBRTC_NETWORK, and for a context with a proxy of its own the list network.trr.stealth.contexts-without-ipv6, which Juggler writes: network/doh; no engine code writes network.dns.disableIPv6)
Test: StealthDeclaredNetwork.* (netwerk/test/gtest/TestStealthIPv6Literal.cpp: AnIPv6LiteralFailsLikeAHostWithNoIPv6Route,
NothingIsBlockedWhileIPv6IsDeclared, AnAddressThatIsNotIPv6OrIPIsLeftAlone, TheConnectFailsWithTheRealErrorAndSendsNothing, TheSameConnectIsNotRefusedWhileTheExitHasIPv6,
AnIPv4MappedLiteralFailsLikeWindowsWhateverTheDeclaration, AnIPv4MappedAddressIsLeftAloneBehindAProxyAndOnTheProxyHop, ADirectConnectToAMappedLiteralFailsAndSendsNothing,
AnHttp3PeerOnIPv6IsRefusedWhenTheExitHasNoIPv6; TestStealthExitFamily.cpp: TheExitOfAContextIsTheProxysOrTheLaunchs, OnlyAnIdIsAContextsOwnProxy, TheFactOfTheLaunchIsTheDeclarationsAndRetailWithout,
TheContextIsReadFromTheTwoPrefs; TestStealthExitOfAContext.cpp: AContextWithAProxyOfItsOwnTakesTheExitOfItsProxyNotTheLaunchs, the connect of a real socket transport: one whose proxy has an exit with IPv6 reaches the layer under the socket, one whose exit has none is refused before it;
the suite name is the one already in the default gtest filter of the candidate); the node tests
juggler/tests/ipv6_literal_fails_like_a_host_with_no_ipv6_route.test.mjs (the only entries of the connect and of the UDP socket, the one reader of the fact) and
juggler/tests/an_ipv6_destination_has_one_entry_per_road.test.mjs (every site that opens a socket is judged: a new one fails there); the wrapper e2e
invisible_playwright/tests/test_ipv6_literal_connect_e2e.py::test_a_direct_ipv6_literal_is_refused_and_one_behind_socks_is_left_to_the_proxy; the wrapper's dual-stack case `e4-v6off` (`tests/_dualstack_matrix.py`, run by `wrapper:tests/test_dualstack_matrix_e2e.py::test_every_cell_reads_what_retail_reads_or_its_difference_is_declared`): a client declared without IPv6 visits a name with an IPv6 hint and connects as the retail client does on an IPv4-only network; it proves the hook `StealthUdpPeerRefused` of `HttpConnectionUDP.cpp`

## What it does

Whether the exit of a browser context has IPv6 is one fact, read where the retail browser gets the answer from the OS: the connect of a TCP socket, the bind of the UDP socket of HTTP/3 and the
family of a DNS lookup (`netwerk/base/StealthExitFamily.{h,cpp}`). Two sources, by what the context is. A context with a proxy of its own (its decimal id is a token of
`network.trr.stealth.contexts`, the list Juggler writes; the `*` of that list is the proxy of the launch, no context's own) has the fact of the exit of that proxy: IPv6 unless its id is a token of
`network.trr.stealth.contexts-without-ipv6` (the core measures the exit; Juggler writes the list). Any other context goes out with the launch, and the fact of the launch is the `v6` of the declaration
(`StealthLaunchExitHasIPv6`: the parser's own answer, `nr_stealth_declared_has_ipv6`; true without a declaration, so a browser run by hand is a retail one, and in a build without WebRTC). No pref is the
shared fact: a pref is read by the DNS family only, and Happy Eyeballs takes IPv6 addresses from the `ipv6hint` of an HTTPS record, so only the refusal at the connect and at the bind covers every road.

With an exit that has no IPv6 a name never resolves to AAAA (network/doh gives the lookup the family IPv4), but `nsHostResolver::FromIPLiteral` hands `http://[2001:db8::1]/` straight to the
socket and the host's own route would decide. Every direct TCP connection (pages, fetch, XHR, WebSocket, Happy Eyeballs, DoH, a
connection to an HTTP proxy) passes `nsSocketTransport::InitiateSocket`, and a SOCKS connection reaches its proxy in
`nsSOCKSSocketInfo::ConnectToProxy`: the transport wraps `PR_Connect` in `StealthConnect` and the SOCKS layer wraps its layer's connect
function pointer in `StealthHopConnect`, which chooses the function that is called. With no IPv6 at the exit, a routable IPv6
destination fails with `PR_NETWORK_UNREACHABLE_ERROR` (WSAENETUNREACH), the unspecified and multicast ones with
`PR_ADDRESS_NOT_AVAILABLE_ERROR`, and nothing is sent; both become `NS_ERROR_CONNECTION_REFUSED` as on Windows. `::1` and link-local addresses are left alone, and so is a destination
behind a SOCKS proxy, which the proxy reaches, not this host. A direct connection to an IPv4-mapped literal (`::ffff:0:0/96`) fails with `PR_ADDRESS_NOT_AVAILABLE_ERROR` whatever the exit has (a Windows socket
with `IPV6_V6ONLY` does), on every OS; the SOCKS layer's own hop to its proxy is exempt from that rule, as the layer may build a mapped address itself.

The exit is the transport's own context: the transport reads its `mOriginAttributes.mUserContextId` through the one friend of ours. The hop to a SOCKS proxy has no context and takes the fact of the launch.

The UDP socket of HTTP/3 has the same rule at its own birth. `HttpConnectionUDP::InitCommon`, for both entries (`Init`, which creates the socket, and `InitWithSocket`, the adopted socket of a tunnel, never refused:
the proxy reaches the peer), starts with the guard `StealthUdpPeerRefused`: a direct connection (no proxy, not inside a tunnel) to a routable IPv6 peer, when the exit of the user context of its connection info has no IPv6, fails
before the socket is kept or bound with `NS_ERROR_CONNECTION_REFUSED` (the answer of `ErrorAccordingToNSPR` for the OS's refusal), and Happy Eyeballs takes the IPv4 address. The class is the one the TCP rule
answers with "no route": loopback, link-local, IPv4-mapped, multicast and the unspecified address are not refused, and IPv4 never is. With an exit that has IPv6 nothing here changes the connection.

## Hooks in Mozilla files

- `netwerk/base/nsSocketTransport2.cpp`:
  - the include of `StealthIPv6Literal.h`, in our block after Mozilla's includes (after the keepalive includes);
  - in `InitiateSocket`, the connect line: `status = StealthConnect(this, fd, &prAddr, NS_SOCKET_CONNECT_TIMEOUT);` is Mozilla's
    `PR_Connect(fd, &prAddr, NS_SOCKET_CONNECT_TIMEOUT)` statement with the called function replaced by ours and the transport, `this`,
    added in front: same statement, same assignment to `status`, Mozilla's arguments in place, no local, and `PR_GetError()` on the next
    line reads our error or `PR_Connect`'s own. The call cannot stay `PR_Connect` in the hook line: nothing may be sent when the
    destination is refused, and `fd` and `prAddr` are born in the middle of the function, so a guard at its head is impossible.
    The overload `StealthConnect(nsSocketTransport*, PRFileDesc*, const PRNetAddr*, PRIntervalTime)` reads the fields of the
    transport through one friend of ours (`StealthSocketTransportAccess`, in `StealthIPv6Literal.cpp`: the address, the two proxy fields, and the user context of the transport's origin attributes, whose fact it asks
    of `StealthContextHasIPv6`) and calls the overload
    `StealthConnect(const NetAddr&, bool aProxyTransparent, const nsACString& aProxyHost, bool aExitHasIPv6, PRFileDesc*, const PRNetAddr*,
    PRIntervalTime)`, which takes the target the way the transport knows it: transparent and with a proxy host means `mNetAddr` is the
    destination of a SOCKS connection, which the proxy reaches (`kBehindSocksProxy`, never judged); else `kDirect`. It then calls the
    6-argument `StealthConnect` that takes the target and the fact of the exit, which the gtests also use.
- `netwerk/base/nsSocketTransport2.h`: the one line `friend struct StealthSocketTransportAccess;` in the class, after
  `friend class nsSocketInputStream;`.
- `netwerk/protocol/http/HttpConnectionUDP.cpp`: the include of `StealthIPv6Literal.h`, in our block after the include of network/proxy-udp (registration), and the guard
  `if (StealthUdpPeerRefused(this, aPeerAddr, isInTunnel)) return NS_ERROR_CONNECTION_REFUSED;` as the first statement of `InitCommon`, before `mSocket = aSocket;` and every bind (a guard, with the value it returns). `InitCommon`
  is the one function both entries run, and this file holds the one `nsIUDPSocket` of `netwerk/protocol` (the node test asserts both).
- Hooks of this feature in files another folder owns (a file has one owner): `netwerk/socket/nsSOCKSIOLayer.cpp` (network/proxy-udp:
  the connect to the proxy: `status = StealthHopConnect(this, fd->lower->methods->connect)(fd->lower, &prProxy, mTimeout);`, Mozilla's
  own expression, the layer's connect, inside our call with the socket info in front and Mozilla's arguments in place; the function
  it returns is chosen before anything is sent, takes the proxy's address from the call's own argument, and is `StealthConnect` with the
  target `kSocksProxyHop` and the fact of the launch on the layer below, which refuses the hop with the error set and nothing sent), `netwerk/base/moz.build` (one line, `UNIFIED_SOURCES += ["StealthExitFamily.cpp",
  "StealthIPv6Literal.cpp"]`, after the list of Mozilla's sources) and `netwerk/test/gtest/moz.build` (network/socks). Their lines are tagged
  `STEALTH-HOOK(network/ipv6-literal)`.

## Our own files

- `netwerk/base/StealthExitFamily.{h,cpp}` (the fact of the exit of a context: the two lists, the launch, the one tokenizer of ids shared with `StealthContextHasProxy`),
  `netwerk/base/StealthIPv6Literal.{h,cpp}` (the connect rule, the UDP peer rule, the hooks' functions),
  `netwerk/test/gtest/{TestStealthIPv6Literal,TestStealthExitFamily,TestStealthExitOfAContext}.cpp`,
  `juggler/tests/ipv6_literal_fails_like_a_host_with_no_ipv6_route.test.mjs` (it asserts the single entry: the one connect of
  `nsSocketTransport2.cpp` is the wrapper on the marked line, the friend is the one line of the class, the choice of target is
  in `StealthIPv6Literal.cpp`, the guard of the UDP socket is the first statement of `InitCommon`, and the fact is read by one file from the two lists and the launch, never from a DNS pref),
  `juggler/tests/an_ipv6_destination_has_one_entry_per_road.test.mjs` (every site of netwerk, dom and security/manager/ssl that opens a socket or creates a transport is judged, so a new road to a destination fails there).
