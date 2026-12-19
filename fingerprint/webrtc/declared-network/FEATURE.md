# fingerprint/webrtc/declared-network

Category: build, other, spoof
Prefs: stealthfox.network.exit_stun_servers (the STUN servers asked once per exit; declared by platform/prefs); the declaration is the environment variable STEALTHFOX_WEBRTC_NETWORK, read where the interfaces are enumerated
Test: StealthDeclaredNetwork.* (dom/media/webrtc/transport/test/gtest/TestStealthDeclaredNetwork.cpp and TestStealthDeclaredNetworkBirth.cpp
(the default address with no socket made; the host ports of a connection through nr_socket_local_create; the responder starts on the loopback
whatever list Mozilla built: TheResponderStartsOnTheLoopbackWhateverListMozillaBuilt; the IPv6 host address of the list is never composed from the declaration:
TheIPv6HostAddressIsNeverComposedFromTheDeclaration), TestStealthExitStunBinding.cpp (the STUN binding of an exit over a real socket of ICE: the command answers at the
fifth transmit of nICEr's client and not before, a late answer is kept, every server is asked at once, an answer that is not IPv6 observes nothing) and
netwerk/test/gtest/TestStealthExitStun.cpp (which exits are observed, the servers of the pref, the key of an exit), in the default gtest filter of
the candidate); StealthExitReflex.* (TestStealthExitReflex.cpp, in the suite list of the candidate: the host IPv6 address of the list is the address observed on the
exit of the connection, with its controls: a context without IPv6, an exit that carries no UDP, an exit never observed, a link-local address; whether the list has it is
a fact of the road of the context, whatever the launch declared: AContextWhoseRoadHasIPv6HasTheHostIPv6AddressOfItsExitWhateverTheLaunchDeclared,
AContextWithNoRoadOfItsOwnHasTheIPv6OfTheLaunch, AContextWhoseRoadHasIPv6AndWhoseExitWasNotObservedIsIPv4OnlyAndTheGuardEnds); the cargo test
mdns_service::stealth_tests::stealth_responder_on_the_loopback_hears_its_own_query; wrapper:tests/test_declared_host_network_e2e.py::test_two_connections_on_one_page_connect_in_the_time_of_retail
(two connections on one page connect in under the responder's first retry: the hooks of `StunAddrsRequestParent.cpp` and `lib.rs` make the responder start on the loopback and hear
itself); the mtransport unit tests gather on a declared adapter (test/gtest_utils.h, test/nr_stealth_test_network.h); the node tests
juggler/tests/ipv6_is_one_fact_of_the_declared_network.test.mjs,
juggler/tests/the_host_network_is_read_nowhere_and_ports_are_the_connections.test.mjs (the only entries of the host reads, the guard of the IPv6 host address and the hook of the observed address) and
juggler/tests/the_exit_is_observed_before_its_command_answers.test.mjs (the three Juggler commands that decide an exit answer after its first observation; the request to the socket process); the wrapper's dual-stack case `e1-permission` (`tests/_dualstack_matrix.py`, run by `wrapper:tests/test_dualstack_matrix_e2e.py::test_every_cell_reads_what_retail_reads_or_its_difference_is_declared`): a page asks for the permission of the camera and reads, through the STUN binding of the exit, the same addresses as retail; it proves the hooks `StealthObserveExit` of `PSocketProcess.ipdl` and `SocketProcessChild.h`

## What it does

The network WebRTC gathers on is declared by the core, never read from the host.

- The declaration is `v4=<private IPv4 of a LAN>;v6=<0|1>`, exactly two fields: a `p6` or a third field is malformed. IPv6 is not an address the core declares: it is a fact of
  the exit (`v6`), and the address is the one the engine observes on the exit.
- R1, the interfaces. `nr_stun_get_addrs` returns the declared adapter: one private IPv4 address of a LAN (RFC 1918) and, with `v6=1`, an IPv6 entry on the same adapter
  that is a placeholder for the address of the exit: the unspecified address `::`, flag TEMPORARY (a retail Windows PC keeps the temporary address, RFC 4941), with
  the adapter's name, type and speed, made in one place (`nr_stealth_ipv6_placeholder`). The list of the launch is the list of the contexts that have no road of their own;
  the list of a context that has one is derived from its road (see the IPv6 host address). The placeholder never reaches a page: the context that gathers replaces it (see the IPv6 host address) or drops it. Without a declaration, or with one that does
  not parse, there is no interface and an error in the log: never a fallback to the host. The OS enumerators (addrs-win32,
  addrs-netlink, addrs-netlink-wireless, addrs-bsd) are in the tree and built as in the tag, and nothing calls them:
  `nr_stun_get_addrs` asks `nr_stealth_declared_addrs` where Mozilla calls `stun_getaddrs_filtered` (its memset and its log loop
  run as Mozilla's). The node test asserts that no source names `stun_getaddrs_filtered` but the enumerators, and that no other
  source of the transport tree reads the adapters of the host.
- The IPv6 host address is the address of the exit. On a retail Windows PC it is the public temporary address of the adapter, and the server reflexive address of the same
  exit equals it (nICEr prunes that one with the permission). The engine has no adapter to read, so it keeps the one thing a PC gets from its own exit: the IPv6 address a STUN
  binding answered on that exit (`StealthExitReflex.{h,cpp}`: a deposit keyed by exit, the direct road of this machine or the pool of a SOCKS5 relay,
  `StealthSocksUdpPoolKey`). The first statement of `nr_ice_set_local_addresses` is the guard `nr_stealth_exit_addrs_guard` (nr_stealth_addrs.h): it makes the list
  the PeerConnection of the context gathers on, with the IPv6 entry a fact of the road of that context (`StealthContextHasIPv6`): with IPv6 on the road the placeholder is there, added
  after the IPv4 entries when the launch's list had none; without IPv6 it is not. It then runs nICEr's own function on that list, whole, so Mozilla's filter judges the true address (a link-local address is dropped as it
  would be; the call the guard makes itself returns 0 in every case, by a sign limited to the thread and to that call). The placeholder becomes the address observed on the exit of this PeerConnection (its proxy config, as `MediaTransportImplNicer::SetProxyConfig` gave it), flag
  TEMPORARY kept; it is dropped, and the connection gathers on IPv4 alone, when the context of the connection has no IPv6 (`StealthContextHasIPv6`, network/ipv6-literal), when the exit carries no
  UDP or is not known yet (a proxy without UDP, a lookup that has not answered), or when nothing was observed on that exit. The last case says so in the log at the level a diagnosis log keeps (a
  connection that starts before the exit is observed). An exit with IPv6 that has no observed address is an open defect, not a declared difference: retail reads the address from its own interface. The cells `direct-cli46u` and
  `e1e-permission-no-udp` of the wrapper's matrix (tests/_dualstack_matrix.py) measure the exit that carries no UDP against retail; no cell measures the connection that starts before the answer. To close it: observe the
  IPv6 address of the exit without UDP (STUN over TCP). Every IPv6 address a STUN binding of a PeerConnection maps is kept for the exit of that PeerConnection
  (`nr_stealth_exit_reflex_observed`, the wrap of the mapped address Mozilla copies into the srflx candidate in `nr_ice_srvrflx_stun_finished_cb`; it returns the address unchanged), an IPv4 one never.
- The first observation of an exit. The first PeerConnection has to find the address already there, so the engine asks once per exit, when the exit is decided: `Browser.setBrowserProxy`,
  `Browser.setNoBrowserProxy` and `Browser.setContextProxy` (Juggler, `TargetRegistry.observeExit` through the service `nsIJugglerExitReflex`, `juggler/exitreflex/`) return the promise of the observation and answer
  after it, so no page starts before. Only an exit that has IPv6 and a road for UDP is observed: this machine's own road, or a SOCKS5 proxy the session measured coherent for UDP
  (`StealthExitPlanOf`); any other exit answers at once. The launch's exit has IPv6 by the declaration (`v6`); the exit of a context by the `v6` of its command. The question is one STUN
  binding request over a socket of ICE on the IPv6 wildcard (with the SOCKS5 UDP layer of the PeerConnections' sockets for a relay, so a relay is asked through its own pool of associations, under the same key),
  to the IPv6 literals of the pref `stealthfox.network.exit_stun_servers` (`"[ip]:port"` entries written by the core; an IPv4 entry, a name or a malformed one is ignored), all at once on the same
  socket: the first answer wins. It is nICEr's own STUN client (stun_client_ctx.cpp, with the retransmission values of its registry), no connect, no `getsockname`, no adapter: the host is not read.
  The command stops waiting at an event of the client, its fifth transmit toward a server (the end of its first four waits), and the observation goes on after it, keeping an address that comes late; the parent
  also ends the wait after the limit of the client if the process that observes never answers (`StealthExitStunLimitGuard`). It runs where the ICE contexts live: the socket process when the sockets of the
  PeerConnections are made there (`media.peerconnection.mtransport_process`; the message `StealthObserveExit` of PSocketProcess, answered with whether an address was observed), the parent otherwise.
  The rules are in `StealthExitStun.h`.
- IPv6 is one fact per context, read where retail receives the answer from the OS. The fact of the launch is the declaration's `v6` (`StealthLaunchExitHasIPv6`, from the parser's own answer
  `nr_stealth_declared_has_ipv6`, quiet, never a second reading); a context with a proxy of its own has the fact of the exit of that proxy, which Juggler publishes as the `v6` token of the entry of its id in
  `network.trr.stealth.roads` (network/doh). The connect of a TCP socket, the UDP socket of HTTP/3 and the family of a DNS lookup read it (network/ipv6-literal, network/doh); no
  pref `network.dns.disableIPv6` is written by anything: a page is never loaded over IPv6 while ICE says there is none, and Happy Eyeballs, which takes IPv6 addresses from the `ipv6hint` of an HTTPS record, finds the
  refusal at the connect, as on a Windows PC with no IPv6 route.
- R2, the default route. The default address of a family is the declared entry of that family of the list the gathering holds after the guard of the exit and Mozilla's filter (the address of the exit stands in the IPv6 entry); there is no route probe (no socket
  connected to the page's server or to a public address, no getsockname): Mozilla's `nr_ice_get_default_address` stays in the file and
  never runs, because the first statement of `nr_ice_get_default_local_address` is the guard `nr_stealth_default_local_address_guard`
  (nr_stealth_addrs.h; it always answers). A family the declaration does not have has no default
  address. A declared machine without a family asks for the family it has (`nr_stealth_default_family`): a page reached over IPv6 on
  a machine declared without IPv6 gets the IPv4 default address (the family of the page's server is a property of the real network
  path, which the declared machine hides: with no default address of the target's
  family the gathering finds no address at all). That choice is made in the guard and only when the context has a target for the lookup
  (`nr_ice_set_target_for_default_local_address_lookup`; the call of `nr_ice_set_local_addresses` that has one passes the target's family,
  as Mozilla writes it): the two calls without a target ask for IPv4 and for IPv6 as they are, so a request for IPv6 on a machine without
  IPv6 has no answer, never the IPv4 address. When there is no address at all the gathering fails as upstream does.
- R3, the sockets. A host UDP socket binds the wildcard of its family on a port of its connection and reports the declared address
  with that port. The ports are consecutive in the order the sockets are made, from a base drawn at random in 49152-65535 for each
  connection, as Windows hands them out; a port another socket holds, or one the system keeps (Windows reserves ranges of the dynamic
  range and answers "access denied"), is skipped, and the search goes through the whole range (`StealthHostPorts::NextAvailable`). The
  connection's counter is a member of `NrIceCtx` (`host_ports_`, drawn at random by the default constructor of `StealthHostPorts`, when the
  context is constructed). `nr_socket_local_create` is ours (nr_stealth_network.cpp): the nICEr socket factory of every context calls it
  (`ctx_socket_factory_vtbl`); for a host UDP socket of a declared address (a connection, UDP, neither wildcard nor loopback) it copies the
  address with the next port of the connection and runs Mozilla's function, renamed `nr_socket_local_create_Mozilla`, whole on it, once per
  try, until the answer is not R_ALREADY (16384 busy ports are R_ALREADY, a copy that fails is R_INTERNAL); every other call goes straight to
  Mozilla's body with the address it was given. The port is registered as the last step of `NrSocket::create`, so a create that aborts
  leaves nothing in the set. A datagram between two sockets of this process goes on the
  kernel's loopback while each end sees the other's declared address (`StealthOwnPorts`); a server on localhost keeps its address.
- mDNS. The parent's responder joins the group on the loopback and sends through it (`nr_stealth_mdns_interfaces`: the list is the
  declaration, whose address the OS does not own, so a join on it fails and the responder would never hear its own query; stealth_interface.rs
  sets, after Mozilla's join loop, the multicast interface to the address it joined on: a query would otherwise leave on the default multicast route and never come
  back to its socket, and on Linux a join on 127.0.0.1 hears nothing without it, captures/mdns-loopback/loopback-join of
  invisible_WebRTC), so the query and the answer for our own .local names make the same round trip as on a real adapter; the names
  answer with the declared address.
- The mtransport unit tests gather on a declared adapter: `MtransportTest::SetUp` calls `StealthDeclareTestNetwork()` after `NR_reg_init()`, which sets
  STEALTHFOX_WEBRTC_NETWORK to a one-adapter declaration (`v4=192.168.10.20;v6=0`) when the environment has none. The variable is read when the interfaces are
  enumerated.

## Hooks in Mozilla files

Each is one line with the marker; the forms are those of STRUCTURE.md.

- `third_party/nICEr/src/stun/addrs.cpp`: our include in a block of ours after util.h (registration), and
  `_status = nr_stealth_declared_addrs(addrs, maxaddrs, count);` where Mozilla calls `stun_getaddrs_filtered` (call wrap, G29:
  the called name changes, the arguments are Mozilla's). The include block of the OS enumerators is Mozilla's, as in the tag.
- `third_party/nICEr/src/ice/ice_ctx.cpp`: our include (registration) and two guards, each the statement that follows the declarations of its function (this is C): in
  `nr_ice_get_default_local_address`
  `if (int rv; nr_stealth_default_local_address_guard(ctx, ip_version, addrs, addr_ct, addrp, &rv)) return rv;` (the route probe and the comparison loop below it never run), and in
  `nr_ice_set_local_addresses` `if (int rv; nr_stealth_exit_addrs_guard(ctx, stun_addrs, stun_addr_ct, &rv)) return rv;` (an anchor after `int default_addr_ct = 0;`: it returns before Mozilla's check of the list and
  before its filter, so the filter judges the address of the exit, and Mozilla's body runs once, on the list the guard made). Both take their result through their own out-parameter and never a Mozilla local.
- `third_party/nICEr/src/ice/ice_candidate.cpp`: our include (registration) and, in `nr_ice_srvrflx_stun_finished_cb`, Mozilla's mapped address inside our call
  (`nr_transport_addr_copy(&cand->addr, nr_stealth_exit_reflex_observed(cb_arg, &cand->u.srvrflx.stun->results.stun_binding_response.mapped_addr));`, a wrap of the expression: the candidate and its
  mapped address are born on that line, and the call hands the address back unchanged).
- `third_party/nICEr/src/stun/addrs-{bsd,netlink,netlink-wireless,win32}.{cpp,h}`, `nicer.gyp`, `moz.yaml`: as in the tag (not in
  this folder's patch). The bsd files are listed in nicer.gyp for every OS and are compiled on every leg as an empty unit (their body is
  under `#if defined(BSD) || defined(DARWIN)`, and nicer.gyp defines `BSD` and `DARWIN` only under its BSD and Mac conditions, `LINUX` and `WIN32` under theirs): the case
  of G25 does not arise, no function of ours served them alone.
- `nricectx.cpp`: the signature of Mozilla's `nr_socket_local_create` is renamed `nr_socket_local_create_Mozilla` (function wrap, G1,
  one line; the continuation line of the signature keeps its alignment). `nricectx.h`: our include in a block of ours, the accessor
  `StealthPorts()` after `GetProxyConfig`, the member `host_ports_` after `proxy_config_` (construction is the default constructor of
  `StealthHostPorts`, so `NrIceCtx::NrIceCtx` and its includes are Mozilla's).
- `netwerk/ipc/PSocketProcess.ipdl`: the message `StealthObserveExit(servers, relay, host, port, user, pass) returns (observed)` after `StealthWarmSocksUdp`
  (registration, one line); `netwerk/ipc/SocketProcessChild.h`: its receiver `RecvStealthObserveExit(..., StealthObserveExitResolver&& aResolve)` after `RecvStealthWarmSocksUdp` (member, one line). The receiver is defined in
  `netwerk/socket/nsSOCKSUDPIOLayer.cpp` (network/proxy-udp, which owns the file), because the ICE contexts of the PeerConnections live in the socket process and the deposit has to be filled there.
- `test/gtest_utils.h`: our include and the notice `StealthDeclareTestNetwork();` right after `NR_reg_init();` in `MtransportTest::SetUp` (where the base has it).
- Build lists: `dom/media/webrtc/transport/{moz.build,common.build,build/moz.build}`: one registration line each, after the closing
  bracket (`EXPORTS.transport += ["../nr_stealth_network.h", "../StealthExitStun.h"]` in build/moz.build, `TEST_DIRS += [...]`, and in common.build the one line
  `include("/dom/media/webrtc/transport/stealth.build")`, which lists our sources (`nr_stealth_network.cpp`, `StealthExitReflex.cpp`, `StealthExitStun.cpp`, `StealthExitStunIpc.cpp`) and their include paths, so
  the PeerConnection build and the gtest build see the same list). The `common.build` line of network/doh is next to ours.
  In `dom/media/webrtc/jsapi/moz.build` one line after the closing bracket of its UNIFIED_SOURCES, `SOURCES += ["StealthExitStunIceGlobals.cpp"]`:
  the one unit of ours that asks for a MediaTransportHandler, whose header needs libwebrtc's headers, which only jsapi's build sees.
- The mDNS responder on the loopback. `ipc/StunAddrsRequestParent.cpp`: our include (registration); Mozilla's block that builds the list
  of the IPv4 addresses of the adapters is Mozilla's, and two one-line wraps decide what it feeds: the condition of
  `SendStunAddrs` is `if (StealthMdnsResponderWanted(!addrstring.empty()))` (true: the responder starts whatever list Mozilla built;
  Mozilla's operand is the argument) and the member of the wrapper object is `mAddrsString(StealthMdnsInterfaces(aAddrsString))`
  (`nr_stealth_mdns_interfaces()`, the loopback, in place of Mozilla's list). `mdns_service/src/lib.rs`: the join loop is Mozilla's, as
  it consumes `addrs`; `let stealth_if = addrs.first().copied();` before it and
  `stealth_interface::set_multicast_if(&socket, stealth_if);` after it (an anchor), so the two socket options keep their order, plus the
  registration `mod stealth_interface;` and `#[cfg(test)] mod stealth_tests;` after `extern crate log;`. The set of the interface and
  its warning are in stealth_interface.rs. Why: the responder joins the mDNS group on the loopback and speaks through it, not on the
  adapters of the list: the list is the declaration, whose address the OS does not own (a join on it fails, and the responder would never
  hear its own query); on the loopback the query and the answer make the same round trip through the responder's thread as on a real
  adapter. The responder speaks through the interface it joined on, or a query would leave on the default multicast route and never come
  back to its socket: on Linux a join on 127.0.0.1 hears nothing without it (captures/mdns-loopback/loopback-join of invisible_WebRTC).
  Tests: the gtest `StealthDeclaredNetwork.TheResponderStartsOnTheLoopbackWhateverListMozillaBuilt` (the two wraps, with the declared
  adapter as the negative control), the cargo test `mdns_service::stealth_tests::stealth_responder_on_the_loopback_hears_its_own_query`
  and the gtest `TheResponderOnTheLoopbackAnswersAQueryForANameItRegistered` (lib.rs; fails without `set_multicast_if_v4` on Linux, or
  without a join on the loopback).
- `dom/media/webrtc/transport/nr_socket_prsock.{h,cpp}` carries the R3 hooks (bind, own ports, loopback rewrite); the file belongs to
  network/proxy-udp, which has the other hooks in it, and the lines tagged `STEALTH-HOOK(fingerprint/webrtc/declared-network)` there call
  the functions below, which live in nr_stealth_network.{h,cpp} (G47). They are pure additions in nr_socket_prsock.cpp, none wraps a
  Mozilla function: `StealthOwnPeerToKernel` (`to = StealthOwnPeerToKernel(&my_addr_, to);`, first statement of `NrSocket::sendto`; the
  rewritten copy lives in a buffer of the calling thread until the next call) and `StealthOwnPeerFromKernel` (`StealthOwnPeerFromKernel(&my_addr_,
  from);` after Mozilla's conversion of the sender in `NrSocket::recvfrom`); the others take the socket's private fields as arguments
  (`my_addr_`, `stealth_own_port_`) and no friend: `StealthOwnPortsOfThisProcess`, `StealthBindAddress`, `StealthBindPortNotAvailable`,
  `StealthDeclaredAddressKept`, `StealthSocketAttachRefusedForTests`, `StealthSocketAttached`, `StealthOwnPortReleased`.

## Our own files

- `dom/media/webrtc/transport/mdns_service/src/stealth_tests.rs`: the cargo test of the responder on the loopback; lib.rs declares it with one line, `#[cfg(test)] mod stealth_tests;  // STEALTH-HOOK(...)`, after `extern crate log;`.
- `dom/media/webrtc/transport/mdns_service/src/stealth_interface.rs`: the multicast interface of the responder's socket, set after the join loop; lib.rs declares it with `mod stealth_interface;  // STEALTH-HOOK(...)`.

- `dom/media/webrtc/transport/nr_stealth_network.{h,cpp}` (the declaration, its parser, the interface list with the IPv6 placeholder, the default address and its guard, the host ports
  and `nr_socket_local_create`, the own-port rewrite, the default family and the two wraps of the mDNS responder),
  `dom/media/webrtc/transport/StealthExitReflex.{h,cpp}` (the deposit of the IPv6 address observed on each exit, the guard of `nr_ice_set_local_addresses` and the wrap of the mapped address),
  `dom/media/webrtc/transport/StealthExitStun.{h,cpp}` (the STUN binding of an exit on nICEr's own client: the servers of the pref, the road of an exit, the key, the wait) and
  `dom/media/webrtc/transport/StealthExitStunIpc.cpp` (which process observes, the request to the socket process, the promise of the parent),
  `dom/media/webrtc/jsapi/StealthExitStunIceGlobals.cpp` (the ICE globals of a process, made by a MediaTransportHandler: in jsapi, whose build alone sees libwebrtc),
  `dom/media/webrtc/transport/stealth.build` (the list of those sources, included by common.build),
  `dom/media/webrtc/transport/nr_stealth_nicer_config.h` (the USE_* definitions of the target `nicer` of `nicer.gyp`, included first by every unit of ours that includes a header of nICEr,
  so the unit sees nICEr's structures as the library is built; prebuild check 15 of the series is red when a unit misses it or when `nicer.gyp` changes its USE_*),
  `dom/media/webrtc/transport/third_party/nICEr/src/stun/nr_stealth_addrs.h` (the C prototypes nICEr's own sources call, with
  nothing but struct names: no path out of nICEr's include directories, so `nicer.gyp` is Mozilla's),
  `juggler/exitreflex/` (`nsIJugglerExitReflex.idl`, `nsJugglerExitReflex.{h,cpp}`, `components.conf`, `moz.build`: the service Juggler asks for the first observation of an exit; built with WebRTC only),
  `dom/media/webrtc/transport/test/nr_stealth_test_network.h`,
  `dom/media/webrtc/transport/test/gtest/{moz.build,TestStealthDeclaredNetwork.cpp,TestStealthDeclaredNetworkBirth.cpp,TestStealthExitReflex.cpp,TestStealthExitStunBinding.cpp}`,
  `netwerk/test/gtest/TestStealthExitStun.cpp`,
  `juggler/tests/ipv6_is_one_fact_of_the_declared_network.test.mjs`,
  `juggler/tests/the_host_network_is_read_nowhere_and_ports_are_the_connections.test.mjs`,
  `juggler/tests/the_exit_is_observed_before_its_command_answers.test.mjs`.
- `third_party/libwebrtc/api/location.h`: a header shim of the libwebrtc overrides, unrelated to the declaration (no other
  folder owns it).
