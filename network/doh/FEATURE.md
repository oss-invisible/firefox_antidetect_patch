# network/doh

Category: build, other
Prefs: network.trr.stealth.roads (ours: declared by platform/prefs, written by juggler/TrrPrefs.js, read in the socket process too); the other network.trr.* are Firefox's own (the build keeps network.trr.async_connInfo off and network.trr.exclude-etc-hosts false)
Test: TestStealthTRRContext.*, TestStealthSessionResolver.* (the flags of a lookup by the proxy of its context, and its family left as its caller gave it: AStandardLookupOfAContextWithoutIPv6KeepsItsFamily) StealthIceResolverContext.* and StealthConnectTarget.* (netwerk/test/gtest and dom/media/webrtc/transport/test/gtest, in the default gtest filter of the candidate; StealthConnectTarget runs the real writer of the HTTP/1.1 CONNECT on a connection info that carries the literal, read back as the proxy reads it, the lookup on the real DNS service and the list of what is held for a lookup, transactions and speculative connections, each case with its control without the literal): they run the functions the hooks call, with fake channels; the clone of a TRR load info keeps the context: gtest `TestStealthTRRContext.TheCloneOfATRRLoadInfoKeepsTheContext` and node `juggler/tests/doh_request_carries_the_context_of_its_lookup.test.mjs`; the DNS of a transaction held for the lookup of its origin: gtest `StealthConnectTarget.TheHoldForTheLookupAndItsEndWriteNoDnsTimeAndBootstrapTimingsGivesTheTimesOfTheConnectionToTheProxy` (Mozilla's `nsHttpTransaction::BootstrapTimings` gives the times of the connection to the proxy) and `StealthConnectTarget.ATransactionArrivingWhileTheLookupRunsIsHeldWithNoDnsTimeOfItsOwn`, the order of what waits for one lookup: the gtest `StealthConnectTarget.TheEndOfTheLookupResumesWhatWaitsInTheOrderItReachedTheGuard` (two speculative connections and a transaction held on one connection info come back as they reached the guard, S1, T, S2, and a failed lookup answers the same three in that order, the transaction closed and the speculative connections given the error, with the list empty after), and the e2e `wrapper:tests/test_a_new_name_costs_dns_time_behind_a_proxy_e2e.py::test_a_new_name_costs_dns_time_behind_a_proxy` (cases http, https and socks5, every visit judged alone against retail Firefox connected directly in the same lab; behind SOCKS5 the lab holds the connection it accepted first until the second CONNECT to the site has arrived, so the connection made ahead of the request wins the handshake; nothing of ours holds or keeps a lookup there); a fetch on a connection already used reads no DNS time behind a proxy, as on retail: the e2e `wrapper:tests/test_a_new_name_costs_dns_time_behind_a_proxy_e2e.py::test_a_fetch_on_a_connection_already_used_reads_no_dns_time_behind_a_proxy` (cases http and https, pair by pair the zero and non-zero pattern of `dns` and `connect` of both fetches against retail's) and the gtest `StealthConnectTarget.ATransactionHeldForTheLookupHasNoDnsTimeBeforeAndNoneFromAConnectionAlreadyUsed`; own lookup times are replaced by the times of the connection, as Mozilla does: the gtest `StealthConnectTarget.OwnLookupTimesWhateverTheyAreAreReplacedByTheTimesOfTheConnectionAsMozillaDoes`; the DNS strategy of a request whose lookup goes to the session's DoH through a tunnel is the origin's: the gtest `StealthConnectTarget.TheDnsStrategyOfAProxyTheBrowserResolvesForIsTheOrigins` (through `nsHttpChannel::ComputeProxyDNSStrategy`), its control `StealthConnectTarget.TheDnsStrategyOfAContextOutsideTheListStaysTheProxys`, `StealthConnectTarget.APlainTextRequestThroughAnHttpProxyLeavesTheNameToTheProxy` (a plain-text request through an HTTP or an HTTPS proxy keeps Mozilla's PROXY) and, for the speculative connection, the xpcshell `netwerk/test/unit/test_stealth_speculative_connect_dns_strategy.js` on the packaged binary (through Mozilla's `nsISpeculativeConnect` and `nsHttpConnectionMgr::DoSpeculativeConnectionInternal`, behind a SOCKS proxy that resolves names itself: a context with an entry in `network.trr.stealth.roads` asks the DNS for its origin, its control with no entry leaves the name to the proxy with no lookup) and the gtest of the helper `StealthConnectTarget.TheStrategyOfASpeculativeConnectionIsTheOriginsWhereTheLookupGoesToTheSessionsDoH`; the retry of a failed DoH lookup: the e2e `wrapper:tests/test_a_refused_first_doh_connect_is_retried_e2e.py::test_a_refused_first_doh_connect_is_retried` (the first CONNECT to the DoH server refused: a 502 for http and https, red on an engine that decides by the channel of the last request; reply 1 for socks5, a refused connection that Mozilla's connection setup retries, a guard green with or without the fix), the e2e `wrapper:tests/test_a_refused_first_doh_connect_is_retried_e2e.py::test_two_refused_doh_connects_after_the_first_exchange_are_retried` (two CONNECTs refused after the first exchange: http and https red with no retry of the lookup; socks5 exercises Mozilla's retry of a refused connection, never the lookup's) and the gtests of `StealthSessionShouldRetryTRR` (`TestStealthSessionResolver.AnIPv4LookupWhoseARequestFailedToConnectIsRetriedAlthoughTheAAAACheckClosedLastWithAChannelInOrder`, `TestStealthSessionResolver.AFailureOfTheChannelIsRetriedWhicheverRequestClosedLast` and the cases that are not retried); the TRR mode of a request of the session: the gtest suite `TestStealthRequestTRRMode.*` (a channel of the session reads the mode TRR-only inside the scope its hook opens and the global mode after, a DoH request of a record of the session takes the timeout of the mode TRR-only) and the four e2e `wrapper:tests/test_a_proxied_request_is_upgraded_by_the_https_record_as_retail_in_trr_mode_3_e2e.py`, `wrapper:tests/test_a_slow_doh_ends_a_lookup_at_the_trr_only_timeout_as_retail_in_trr_mode_3_e2e.py`, `wrapper:tests/test_the_channel_of_a_proxied_request_waits_for_the_https_record_as_retail_in_trr_mode_3_e2e.py` and `wrapper:tests/test_the_first_visit_of_a_proxied_request_to_an_h3_site_is_h3_as_retail_in_trr_mode_3_e2e.py`; the timeout of that request is Mozilla's 1500 on the pref and the TRR-only one through the two hooks of `TRR.cpp` and `TRRService.cpp`: node `juggler/tests/a_proxied_doh_lookup_has_the_trr_only_timeout.test.mjs`
for the templates of the two channel classes (a failed lookup, a refused answer, a cancellation, a context with a proxy), a real channel for the context of a DoH request, a real socket transport for the TLS over a tunnel, and the socket process and the parent replayed in the order of sending for the message of the context (with the control: a constructor without its message has no context); the node
tests of juggler/tests (HOOKS.json declares the hooks, and these tests assert the only entry and the order against Mozilla's statements): dns_has_no_gate_of_ours, doh_never_goes_direct_when_its_proxy_is_lost,
doh_request_carries_the_context_of_its_lookup, the_connect_of_a_proxied_tunnel_names_the_address_the_browser_resolved (the hooks of the HTTP/1.1 and HTTP/2 tunnels and of the manager, and the reason the HTTP/3 tunnel has none), proxy_info_leaves_name_resolution_to_the_browser,
trr_connection_info_is_not_cached_in_this_build, etc_hosts_exclusion_is_off, http_proxy_credentials_are_sent_preemptively_for_doh,
parental_controls_are_declared_off_where_the_os_is_read, doh_tunnel_is_not_shared_between_credentials,
doh_request_on_the_main_thread_fails_closed, no_channel_leaves_before_the_session_proxy_is_decided,
no_channel_leaves_before_the_network_observer_exists, no_ping_leaves_before_the_session_proxy_is_decided, no_lookup_asks_for_the_system_resolver, trr_follows_the_proxies_present,
warnings_reach_a_sink_that_is_not_gated, the_ice_name_is_resolved_in_the_context_of_the_peer_connection, the_ocsp_request_keeps_the_context_of_the_page,
the_profile_lock_looks_up_no_host_name, the_resolver_chooses_by_context, the_context_list_matches_the_registry (the roads pref is what the registry says), an_ipv6_destination_has_one_entry_per_road (network/ipv6-literal; its DNS entry asserts the two lines of the resolver hook and that the resolver reads the fact of the exit once, in `StealthSessionOrderOfTheExit`), the_safebrowsing_completion_keeps_the_context_of_the_page, a_doh_request_answered_direct_is_ended,
a_channel_of_a_proxied_context_is_ended_when_its_proxy_lookup_fails (nsHttpChannel.cpp keeps nine tagged lines), happy_eyeballs_through_the_session_proxy_is_one_decision (the five hooks of Happy Eyeballs, each in its place with Mozilla's expression unchanged inside our call, the decision they read, and that the request of the DoH server never reads it); the speculative connection through a proxy (the guard of `OnProxyAvailable`): the wrapper's dual-stack case `preconnect-http-proxy` (`tests/_dualstack_matrix.py`, run by `wrapper:tests/test_dualstack_matrix_e2e.py::test_every_cell_reads_what_retail_reads_or_its_difference_is_declared`: what reaches the site before the request of a page's `<link rel=preconnect>`, against stock: expected as retail through a SOCKS5 proxy and through an HTTP or HTTPS proxy, where the CONNECT leaves ahead of the request, as the connection of a user at the exit of the proxy does: the transaction `StealthTunnelSpeculation` and the hook of `DnsAndConnectSocket::SetupConn`), and gtest `StealthConnectTarget.*` for its connection info (the hash key of the request that follows through every kind of proxy, with the controls Mozilla's code keeps) and for the ban on local addresses, which judges the site and not the proxy (the same wrapper cases, whose proxies on Linux have a private address, read it from the site), and the case `d-h2-authority-of-an-ipv6-literal` of the same function (a proxy that takes CONNECT inside HTTP/2 is asked for the IPv6 literal of a site and the raw `:authority` it records is `[address]:port`; it proves the hook `StealthConnectHost` of `Http2StreamTunnel.cpp`); the speculative connection through an HTTP or HTTPS proxy sends its CONNECT ahead of the request and handshakes with the site: the gtest suite `StealthTunnelSpeculation.*` (TestStealthTunnelSpeculation.cpp: the reader of the head of the answer, the hook of `SetupConn`, the guard that gives the transaction only to the tunnel of an HTTP or HTTPS proxy, the CONNECT with no Proxy-Authorization of its own, the answers 200, 407 and the others, and the whole path with a proxy on a socket, `StealthTunnelSpeculation.ASpeculativeConnectionThroughAnHttpProxyWritesTheConnectAndTheClientHelloFollowsThe200`, with its control: Mozilla's speculative transaction reads no answer) and the node test `juggler/tests/an_http_proxy_of_the_session_tunnels_every_request.test.mjs` (an http or an https proxy of the session carries the tunnel flag, a SOCKS proxy never); the HTTPS record inside a tunnel of the session (part C): the gtests `StealthConnectTarget.ThePreconnectInATunnelOfTheSessionAsksForTheHttpsRecordAndAnyOtherTunnelDoesNot` and `StealthConnectTarget.AChannelInATunnelOfTheSessionAsksForTheHttpsRecordAndMozillasValueIsNeverTakenAway`, and `StealthConnectTarget.ThePreconnectBehindAProxyOfTheSessionAsksForTheHttpsRecordOnlyWhereTheRetailExitAsksForIt` (through the HTTP and the HTTPS proxy of the session an http:// origin asks for no record, in the strategy of the speculative connection and in the preconnect, as the retail exit does, where FirstHopSSL() is EndToEndSSL(), and an https:// origin asks; a context outside the list keeps Mozilla's value), and the columns `https_rr` of the cells of the HTTP and HTTPS proxies of the same wrapper function `wrapper:tests/test_dualstack_matrix_e2e.py::test_every_cell_reads_what_retail_reads_or_its_difference_is_declared`; the plain-text request behind such a proxy is a CONNECT to port 80, never a fallback: the cells `e2-plain-http-connect-refused` of the same function (a proxy that refuses the CONNECT to port 80 fails the http:// page with the error of Mozilla, and no request in absolute form leaves) and `e2-https-connect-allowed` (its control: the https page behind the same proxy goes through a CONNECT to the port of the site that the proxy serves); Happy Eyeballs through the SOCKS5 proxy of the session: the gtests `StealthConnectTarget.TheConnectionInfoOfAnAltSvcMappingHasHappyEyeballsBehindTheSocks5ProxyOfTheSessionOnly` (the connection info of both kinds of Alt-Svc mapping, for every kind of proxy, a context in and out of the list, the pref on and off, and no proxy), `StealthConnectTarget.ThePreconnectBehindTheSocks5ProxyOfTheSessionHasHappyEyeballsAndLeavesTheHttpsRecordToIt` (the same controls; with Happy Eyeballs the connection manager is not asked for the record), `StealthConnectTarget.HappyEyeballsThroughAProxyIsOneDecisionTheSocks5ProxyOfTheSession` (the truth table of the decision and of the three functions the hooks call, `StealthPreferIPv4ForTheExit` on an exit with and without IPv6; with `TRR_DEFAULT_MODE`, the mode of the connection info of a mapping, the name of the DoH server and any other name give one decision, and the form of the three Alt-Svc hooks, with the proxy and the attributes the connection info is built from, gives what the form with that connection info gives, for every proxy and context) and `StealthConnectTarget.ThePreconnectHasTheHashKeyOfTheRequestWithAndWithoutHappyEyeballs` (the hash key of the preconnect against the one the request has after the hook of `canUseHappyEyeballs`, and its Happy Eyeballs byte); the e2e that pass through Mozilla's code: `wrapper:tests/test_nothing_of_a_context_leaves_but_through_its_proxy_e2e.py::test_a_probe_of_a_context_leaves_only_through_its_proxy[fetch-name-socks5-he]` (the hooks of `nsHttpChannel::BeginConnect`, nsHttpChannel.cpp:8365, and of `HappyEyeballsConnectionAttempt::CreateHappyEyeballs`, HappyEyeballsConnectionAttempt.cpp:190: the fetch by name of a page behind the SOCKS5 proxy of the session with Happy Eyeballs on leaves only by the proxy) and `wrapper:tests/test_http3_through_the_proxy_e2e.py::test_a_page_behind_a_gateway_that_relays_udp_starts_on_h2_reaches_h3_within_five_visits_and_the_quic_goes_by_the_relay` (the hooks of `AltSvcCache::UpdateAltServiceMapping`, AlternateServices.cpp:939, and `AltSvcMapping::GetConnectionInfo`, :463: the h3 Alt-Svc learned behind the SOCKS5 proxy of the session that carries UDP, its validation and the mapping of the visits after); the hook of `Http3FirstAltSvcMapping::GetConnectionInfo` (:1188) has only the gtest `StealthConnectTarget.TheConnectionInfoOfAnAltSvcMappingHasHappyEyeballsBehindTheSocks5ProxyOfTheSessionOnly`, because an `Http3FirstAltSvcMapping` is born only with `aForceHttp3First` (AlternateServices.cpp:998), which no caller passes; the order of the record of a lookup of the session: the gtests `StealthDeclaredNetwork.ALookupOfTheSessionOnAnExitWithoutIPv6FinishesWithTheIPv4AddressesFirst`, `StealthDeclaredNetwork.OnAnExitWithIPv6TheOrderOfTheRecordStays`, `StealthDeclaredNetwork.ALookupThatIsNotTheSessionsKeepsItsOrder`, `StealthDeclaredNetwork.TheExitFamilyFirstIsAStablePartition` and `StealthDeclaredNetwork.ARecordOfOnlyIPv6AddressesKeepsItsOrderAndTheUdpSocketRefusesItsFirstAddress` (netwerk/test/gtest/TestStealthExitFamily.cpp, with the other cases of network/ipv6-literal), the e2e `wrapper:tests/test_dualstack_matrix_e2e.py::test_every_cell_reads_what_retail_reads_or_its_difference_is_declared` for the line of the hook of `nsHostResolver::CompleteLookupLocked` (its cell `context-a` of `tests/_dualstack_matrix.py`: two contexts have each a proxy of their own, SOCKS5 and HTTP, with an exit of only IPv4, and the check `order` expects the families of the CONNECTs to the site, in the order they first appear, to be those of retail at an exit with only IPv4), and the node test `juggler/tests/ipv6_literal_fails_like_a_host_with_no_ipv6_route.test.mjs` for the line of the hook, its place before `different_rrset` and `network.dns.preferIPv6`, and the one rule shared by the order and the CONNECT

## What it does

Behind a proxy the names are resolved by Firefox's own DNS-over-HTTPS (TRR), and the DoH request leaves by the proxy of the
browser context whose lookup caused it. There is no DNS gate of ours: the resolver is upstream's, and the proxy info does not
tell the proxy to resolve the host (the browser resolves the name and connects to the IP).

- The context. `StealthTRRContext` (netwerk/ipc) takes the user context id from the lookup's origin suffix and gives it to the load
  info of the TRR channel (`TRRLoadInfo` keeps the origin attributes, also in its clone, which reads them through `StealthLoadInfoAccess`, a friend of `TRRLoadInfo`: no `const_cast` of the getter) and to the stand-in channel of the proxy
  lookup, so the proxy filters (the Juggler's) answer for that context. The default context carries nothing: the browser's proxy
  answers it, as upstream. The cached connection info of the default server is not used for another context. The context reaches the
  proxy lookup without a parameter in any Mozilla signature: it is state of ours (`StealthTRRContext`), set by `TRRServiceChannel::ResolveProxy` on the
  statement before `ProxyConfigLookup::Create` (`StealthSetTRRLookupContext`, "pending") and taken by the first statement of `Create`
  (`StealthEnterTRRLookupContext`: pending becomes "active"), so a lookup never carries the context of another and a lookup nobody set a context for has none.
  Where `Create` builds the stand-in channel the active context is given to it (`StealthApplyTRRLookupContext`). In the socket process
  `ProxyConfigLookupChild::Create` sends the active context in a message of PSocketProcess, `StealthProxyLookupOrigin`, always (empty when empty),
  right before the constructor of PProxyConfigLookup; the parent parks it in the slot of the socket process actor
  (`SocketProcessParent::RecvStealthProxyLookupOrigin`) and the first statement of `RecvPProxyConfigLookupConstructor` takes it
  (`StealthTakeParkedTRRLookupContext`). The messages of one protocol arrive in the order they were sent, the take empties the slot and the next
  message overwrites it, so a lookup made in the parent process in between never reads it.
- Behind an http or https proxy the tunnel goes to the address the browser resolved. A name is resolved by DoH through the proxy of the
  context (as a SOCKS proxy is already sent the address), and the CONNECT of the two tunnels a session has (HTTP/1.1, HTTP/2) names that address
  instead of the name, so the proxy resolves nothing of its own and the page's connection cannot end on an address the DoH answer does not
  have. The address is kept in the connection info (`StealthConnectLiteral` in `nsHttpConnectionInfo`: state, address, and one list of what is held for the lookup, the transactions and the speculative connections in the order they reached the guard),
  outside the hash key and the IPC; a clone made after a finished lookup keeps it (`StealthConnectCarryLiteral` in `nsHttpConnectionInfo::Clone`,
  one anchor: a transaction told to leave HTTP/2 replaces its connection info by a clone). The first statement of
  `nsHttpConnectionMgr::ProcessNewTransaction` (`StealthConnectTargetPending`) holds a transaction whose CONNECT must name an address until the
  lookup is over; every transaction that meets the same connection info meanwhile waits on the same list, and the end of the lookup gives the whole list its
  answer, once and in the order they reached the guard (`StealthConnectFinish`): each transaction goes through the manager again, or is closed with the error of the lookup. On a road that sends an address, a name that does not
  resolve ends the transaction and the CONNECT never falls back to the name: there is no address to send. On a road that sends the name
  (`StealthRouteOfConnection(aCi).mNameToProxy`), a lookup with no answer ends nothing: the connection info is settled with an empty literal before any
  transaction is resumed (a resumed transaction finds it settled in `StealthConnectTargetPending` and is not held again), and the CONNECT names the origin,
  as the retail's does with no lookup of its own. The lookup is the browser's own: `AsyncResolveNative` with the attributes of the
  connection info and the flags of `DnsAndConnectSocket::SetupDnsFlags` (refresh, family, the TRR mode of the transaction, ignore SOCKS DNS), and its
  answer is the first address of the record, with no retry on another. A held transaction writes no DNS time of its own: `nsHttpTransaction.cpp` and `nsHttpTransaction.h` carry no line of ours, and
  `domainLookupStart` and `domainLookupEnd` of Navigation and Resource Timing are the times Mozilla sets (the prefetch of the channel and the socket transport),
  with `nsHttpTransaction::BootstrapTimings` handing over the times of the connection to the proxy, as in Firefox. Behind a SOCKS proxy that is sent the address
  (not `TRANSPARENT_PROXY_RESOLVES_HOST`) nothing is held: the times are Mozilla's. The IPv6 address a name resolved to is written between brackets in the
  authority of every tunnel (RFC 3986): the HTTP/2 `:authority` is joined by hand by Mozilla, so its hook line chooses the host and
  Mozilla's `NS_GenerateHostPort` writes it, called as it is with no port (the same function HTTP/1.1 gives the host to through
  `GenerateHostPort`): no copy of its brackets or of its zone cut is ours. An origin the
  browser does not replace (the URL already holds the address) keeps Mozilla's string: `StealthConnectAuthorityOf` returns it unchanged, so
  its HTTP/2 `:authority` has no brackets, as in Mozilla's Firefox (Mozilla's own defect, not ours to fix: port-08). The HTTP/3 tunnel (`Http3StreamTunnel::TryActivating`) is not hooked: only a proxy of the type `masque` opens one
  (`mIsHttp3ProxyConnection` is true only for it, `nsHttpConnectionInfo.cpp`), and a session never has one, because the protocol of Juggler admits
  only `http`, `https`, `socks` and `socks4` for `setBrowserProxy` and `setContextProxy`; a node test fixes that reason and is red the day it changes.
  A speculative connection to a name behind such a proxy waits for the same lookup
  (`StealthConnectSpeculationPending`, first statement of `DoSpeculativeConnectionInternal`), on the list of the transactions (`StealthConnectHoldSpeculation`), so one that reached the guard before a transaction is resumed before it, as the socket thread of Mozilla runs its events in the order they came; it is made again through `DoSpeculativeConnection`
  once the address is in the connection info; a lookup that fails lets it drop, on every road (the transactions that wait beside it are resumed on a
  road that sends the name, and it is given the error). Open defect: on a road that sends the name, a lookup without an answer delays the CONNECT by the
  duration of the lookup (a DoH host that breaks TLS: a fast failure plus one retry; a DoH host that never answers: up to the TRR-only request timeout,
  30 s), where the retail makes no lookup; not seen on a real proxy, not measured. The DoH server is not resolved by DoH (it would wait for itself): its
  CONNECT goes to `network.trr.bootstrapAddr` when `TRRService::MaybeBootstrap` has one for it and the value is an address, and names the server
  otherwise. What stays the name: the origin of the connection info (`Origin()`), the SNI and the certificate check, the Host of the request
  inside the tunnel, the port. Behind an http or https proxy of the session every request is a tunnel, a plain-text http:// one too: Juggler sets
  `ALWAYS_TUNNEL_VIA_PROXY` on the proxy info it builds (`tunnelFlagFor`, juggler/SessionRoute.js:134-136), necko turns it into `RESOLVE_ALWAYS_TUNNEL`
  (nsProxyInfo.cpp:64-65, nsProtocolProxyService.cpp:2112-2113) and the connection info into a CONNECT (nsHttpConnectionInfo.cpp:112-117), so a request to port 80
  is a CONNECT to port 80 that names the address, never an absolute URI. A proxy that refuses it ends the request with the error Mozilla gives the status of its
  answer (`HttpProxyResponseToErrorCode`, called by `nsHttpChannel::ProcessFailedProxyConnect`, nsHttpChannel.cpp:2761: 403 `NS_ERROR_PROXY_FORBIDDEN`, 405
  `NS_ERROR_PROXY_METHOD_NOT_ALLOWED`, 400, 404 and 500 `NS_ERROR_UNKNOWN_HOST`, nsHttp.cpp:866-884, any status with no case of its own
  `NS_ERROR_PROXY_CONNECTION_REFUSED`, nsHttp.cpp:975-976), and nothing falls back to the absolute URI. A proxy that is not the session's has no flag: its plain-text
  request is no CONNECT and keeps its absolute URI (`NameIsLeftToTheHttpProxy`, StealthConnectTarget.cpp:202-204). A SOCKS proxy tunnels by nature and takes no
  flag, and neither a MASQUE proxy nor an HTTP/3 origin does (`tunnelFlagFor` gives it to the types `http` and `https` only). A SOCKS proxy, no proxy,
  the wildcard connection info of an HTTP/2 proxy, an HTTP/3 origin and an origin that is already an address need no lookup and are untouched.
  A page's speculative connection (`<link rel=preconnect>`) whose proxy lookup answers with a proxy is started through that proxy
  where Mozilla's code drops it once a proxy is set (`IOServiceProxyCallback::OnProxyAvailable`, "proxies dont do
  speculative connect"): `StealthSpeculativeThroughProxy` builds the connection info as `nsHttpChannel` builds the request's (the proxy, the origin
  attributes, the anonymous and private flags, the HTTP/3 policy, the Alt-Svc mapping behind a SOCKS proxy, Happy Eyeballs behind the SOCKS5 proxy of the session: the hash key of the request that follows)
  and hands it to the connection manager, never to `nsHttpHandler::SpeculativeConnectInternal`, whose connection info has no proxy. Through a SOCKS
  proxy every origin is connected, and the socket transport resolves the name as it does for the request: the site is expected to see the connection
  ahead of the request, as it does for a user at the exit of the proxy. Through an HTTP or HTTPS proxy of the session every origin is a tunnel (above), a plain-text one too, and it is started
  (`StealthSpeculativeConnectionOfTheProxy` leaves out only a connection info that has no CONNECT, `NameIsLeftToTheHttpProxy`, StealthConnectTarget.cpp:560-620, the test at :610:
  the plain-text origin behind a proxy that is not the session's). The transaction of such a speculative connection is a `StealthTunnelSpeculation`
  (StealthTunnelSpeculation.h:99-118): the guard `StealthConnectSpeculationPending` gives it to the manager in place of Mozilla's `SpeculativeTransaction` once the
  origin of the tunnel is known, and once (`StealthTunnelSpeculationFor`, StealthTunnelSpeculation.cpp:198-224: not for a fallback, not for a transaction that already is one, not for the
  wildcard connection info of an HTTP/2 proxy or an HTTP/3 origin). Mozilla's `DnsAndConnectSocket::SetupConn` gives no null transaction to a connection that uses CONNECT
  (`FirstHopSSL() && !UsingConnect()`, "the NullHttpTransaction does not know how to drive Connect"), so the connection to the proxy alone opened and the site saw
  nothing before the request. The one hook of `SetupConn` (`StealthTunnelDrivesConnect`, DnsAndConnectSocket.cpp:730, on the branch of the idle connections) lets a
  `StealthTunnelSpeculation` drive the connection and gives Mozilla's value to every other transaction, no transaction too (StealthTunnelSpeculation.cpp:226-233);
  the other branch (:697) stays Mozilla's. Then Mozilla's code runs: `nsHttpConnection` writes the CONNECT of the null transaction's request head
  (`MakeConnectString`, no Proxy-Authorization of its own: a proxy that asks for credentials answers 407 and the site is sent nothing). The transaction reads the head of the
  answer (`StealthTunnelHeadReader::Feed`, StealthTunnelSpeculation.cpp:47-108): it splits the lines and gives them to Mozilla's `nsHttpResponseHead::ParseStatusLine` and
  `ParseHeaderLine`; an interim answer (1xx but 101) is dropped and the next one read, as `nsHttpTransaction::ParseLineSegment` does
  (STEALTH-MIRROR `interim-1xx-dropped`, StealthTunnelSpeculation.cpp:77-78). It gives the head to the connection (`OnHeadersAvailable`, `HandleTunnelResponse`): on a 200
  the connection goes on with the TLS handshake of the site on the same socket (or on the TLS layer of an HTTPS proxy) and the transaction is a null one,
  so the connection goes to the pool where the request that follows finds it by its hash key; any other answer closes the transaction with the error of Mozilla for its
  status (`HttpProxyResponseToErrorCode`) and the connection is not used again, and a speculative connection fails in silence. The site sees the connection before
  the request, as it does for a user at the exit of the proxy. A proxy that answers h2 (HTTPS proxy): the tunnel of a request is a stream (`Http2StreamTunnel`) that no
  transaction other than an `nsHttpTransaction` opens (nsHttpConnection.cpp:734-737), so there the connection to the proxy is made and warmed and the transaction
  is reset (StealthTunnelSpeculation.h:48-50).
  Inside a tunnel of a proxy of the session the channel asks for the HTTPS record where the session's DoH resolves the origin, as the retail
  does with no proxy (`StealthChannelAsksForTheRecordInATunnel`, StealthConnectTarget.cpp:464-472, the wrap of the hook in `nsHttpChannel::BeginConnect`,
  nsHttpChannel.cpp:8346; the rule of the lookup is `SessionDoHResolvesTheOriginOf`, StealthConnectTarget.cpp:215-217). The preconnect asks where the retail exit asks, which is where the browser resolves the origin with the DoH of the session
  and the origin is https (`SessionTunnelAsksForHTTPSRR`, StealthConnectTarget.cpp:225-227: `SessionDoHResolvesTheOriginOf(ci) && ci->EndToEndSSL()`, the one decision that
  `StealthSpeculationDNSStrategy`, StealthConnectTarget.cpp:474-481, and `StealthSpeculativeAsksForHTTPSRR`, StealthConnectTarget.cpp:622-634, both read). Mozilla lets the record be asked where `FirstHopSSL()` is true
  (HTTPSRecordResolver.cpp:60-63), which is `EndToEndSSL()` at the exit with no proxy and, behind an HTTPS proxy, the TLS to the proxy, so an http:// origin asks for no record there either: the strategy of its speculative connection
  keeps Mozilla's value and the record is not asked, and the connection manager does not wait for it before the connection that follows. A preconnect that has Happy Eyeballs leaves the record to it (below); Mozilla's value (the record is kept off in a tunnel that is not the session's) is never taken away.
  No proxy and a MASQUE proxy stay Mozilla's; a failed answer of the proxy service connects nothing for a context whose proxy is mandatory.
  Mozilla refuses a speculative connection to a local address (10/8, 172.16/12, 192.168/16, link local, unique local). Here the ban judges the site,
  never the proxy, as it does for a user at the exit of the proxy: `nsHttpConnectionInfo::HostIsLocalIPLiteral` tests the origin
  (`StealthConnectSiteHost`), the socket to an HTTP or HTTPS proxy does not get `DISABLE_RFC1918` (`StealthConnectDisablesRfc1918`: its peer is the
  proxy), and a tunnel whose resolved literal is a local address drops in `StealthConnectSpeculationPending` (`StealthConnectLiteralIsRefused`). Through
  a SOCKS proxy the socket keeps the flag, because the address it holds is the site's. `allow1918` is raised for no one. The DoH server follows the same rule.
- Fail closed. A DoH request whose proxy lookup fails or cannot start ends with an error (`StealthTRRProxyFailure`) instead of
  failing over to DIRECT, which would send the name from the machine's own address. A cancellation keeps its own code.
- One retry of a failed DoH lookup. A lookup of the session (TRR only, no server of its own, a context with a proxy: `StealthSessionContextOfLookup`, StealthSessionResolver.cpp:238-256, the one predicate the order of the record below shares), on its first attempt,
  that failed and is not definitive, is sent once more on a new connection, as Mozilla already does after an authentication error of the
  proxy: the first statement of `nsHostResolver::MaybeRetryTRRLookup` (`StealthSessionRetryTRR`) calls Mozilla's `DoRetryTRR`. It decides by
  the reason TRRQuery keeps for each type of the lookup (`StealthTRRQueryReasons` reads them from the record's TRRQuery), by the family of the
  lookup as TRRQuery does: the A request for IPv4, the AAAA request for IPv6, either for an unspecified family; never by the channel of the
  last request, which after a failed A request is the AAAA check TRRQuery sends. Retried: a connection failure
  (`IsConnectionFailedTRRSkipReason`: the proxy refused the CONNECT or answered it with an error, the connection was refused, reset or
  closed, the SOCKS reply was an error). Not retried: a timeout, an HTTP error of the server, an answer of the server (no such name, no
  answers, a failed or undecodable answer), a cancellation, a 401 or 407 of the proxy (Mozilla's own path), a second attempt, and a name that
  resolved. `DontUseTRRThread` is not called: it is global, and would change the lookups of every other context.
- Fail closed on the main thread too. With no socket process, or after a proxy 401/407, the DoH request is sent from the main thread by a
  real `nsHttpChannel` (DNSUtils::CreateChannelHelper), whose own `OnProxyAvailable` would fail over to DIRECT. `StealthFailClosedOnProxyFailure`
  is true for a TRR channel, not cancelled, whose proxy lookup failed: it ends with `StealthTRRProxyFailure`. Other channels keep upstream's behaviour.
  The two channel classes reach the rule through templates of `StealthTRRContext.h` (`StealthTRRServiceProxyLookup` and
  `StealthTRRServiceOnProxyAnswer` for `TRRServiceChannel`, `StealthChannelProxyLookup` and `StealthChannelOnProxyAnswer` for `nsHttpChannel`),
  each read as a value of Mozilla's own call: the lookup of `ResolveProxy()` and the answer of `OnProxyAvailable` (`StealthChannelProxyLookup` returns at once for a lookup that went well, reading nothing). A failed lookup that must fail
  closed ends the channel and gives `NS_OK`, so the caller returns as it does after a lookup that went well. The anchor of the two answer hooks is
  `nsresult rv;`: above `mProxyRequest = nullptr` the reference to the finished lookup would survive `AsyncAbort`, and at the head of
  `TRRServiceChannel::OnProxyAvailable` the function still runs on the wrong thread (it is re-dispatched).
- The tunnel is isolated by credentials. The connection info of a DoH request carries the origin attributes of the context, so the tunnel
  (CONNECT through the proxy, which is authenticated) of one browser context is never reused by another context with other credentials.
- Parental controls are declared off, where the OS is read. The constructor of the Windows `nsIParentalControlsService` implementation
  returns before its first OS call (`StealthParentalControlsDeclared`, a header of toolkit/components/parentalcontrols): its
  initialisation list already holds the declared value (off). The Default (Linux) implementation reads no host and has its own `mEnabled(false)`;
  it is Mozilla's, as the Cocoa and Android ones are. Every reader (`nsHttpHandler`, the DoH heuristics, downloads,
  `CanonicalBrowsingContext`) goes through the service and sees the same value, so a host setting does not skip TRR
  (TRR_PARENTAL_CONTROL), add "Prefer: safe", or block downloads. The hosts file is not an exclusion either:
  `network.trr.exclude-etc-hosts` is false (guarded by a test).
- No lookup asks for the system resolver. Under TRR mode 3 a lookup that asks for the request mode "TRR disabled" is answered by the
  host's resolver anyway, so the request is resolved once, where every lookup enters the host resolver: `nsHostResolver::ResolveHost`
  and `DetachCallback` (the two functions that build the key of a record from the caller's flags and family) call `StealthApplySessionFlags`
  first (netwerk/dns/StealthSessionResolver: it puts the flags through `StealthFlagsFollowSession` from their address and leaves the family as it came, below), which sets the two TRR mode bits by the proxy of the lookup's context. Only those bits:
  `RESOLVE_DISABLE_TRR` and every other flag stay. The one request that keeps its mode is the DoH request's own lookup of its
  server's name (resolving it through DoH would wait for itself). Without a proxy the mode is 0 and nothing changes. The services
  that stay on as in retail (`NetworkConnectivityService`, the captive portal detection and its tab, the OCSP channels) are
  Mozilla's, byte for byte. The test pins the central hook, that those files carry no change from the release, and an allowlist of
  every remaining TRR-disabling occurrence in non-test source, each with its verdict.
- A lookup asks for the family Mozilla gives it; the family of the exit is met where the answer is finished and where the browser connects. The two hook lines
  `StealthApplySessionFlags(aHost, aOriginAttributes, type, &flags, &af)` in `ResolveHost` and `StealthApplySessionFlags(host, aOriginAttributes, aType, &flags, &af)` in
  `DetachCallback` pass `&af` as the contract of the hook, and the function writes the flags only (`*aFlags = StealthFlagsFollowSession(...)`,
  StealthSessionResolver.cpp:178) and never `*aAf`: the record key of a lookup and of its cancellation is what the caller gave, and a lookup of a context with a proxy asks
  for the A and the AAAA of an unspecified family, as the retail does (over DoH `TRRQuery::DispatchLookup` skips the AAAA only when `network.dns.disableIPv6` is set,
  TRRQuery.cpp:128-134; nothing in the engine writes that pref). Whether the exit of a context has IPv6 is one fact,
  `StealthContextHasIPv6` of the user context (netwerk/base/StealthExitFamily.cpp:54: the exit of the proxy of a context that has one, the launch's otherwise;
  network/ipv6-literal), read where the retail receives the answer of the OS and by the context of the one that asks, never to choose what a lookup asks: the connect of a TCP socket
  (`StealthSocketTransportAccess::Connect`, StealthIPv6Literal.cpp:86-96, the transport's user context, into `StealthConnect`, which judges an IPv6 destination by it, :57); the order of the
  record a lookup of the session finishes with; the address the CONNECT of a tunnel takes from the record; and the peer of an HTTP/3 connection. The rule of the family is written once
  (netwerk/base/StealthExitFamily.cpp): `StealthExitHasFamilyOf` (:69-71) says an address is one the exit can reach when the exit has IPv6 or the address is IPv4, as a host with no IPv6 route
  reaches no IPv6 address, and the two functions below call it.
  - The order of the record. `StealthSessionOrderOfTheExit` (StealthSessionResolver.cpp:258-277, the one reading of the fact in the resolver) is called by the line
    `newRRSet = StealthSessionOrderOfTheExit(rec->mEffectiveTRRMode, rec->mTrrServer, rec->originSuffix, newRRSet);` right after `RefPtr<AddrInfo> newRRSet(aNewRRSet);` in
    `nsHostResolver::CompleteLookupLocked` (nsHostResolver.cpp:1520), where the complete answer of a lookup enters the resolver: `TRRQuery` has already merged the A and the AAAA answers with the IPv6
    addresses first (`merge_rrset`, TRRQuery.cpp:19-38 and :268), and Mozilla has not yet compared the answer with the record (`different_rrset`), stored it or ordered it by
    `network.dns.preferIPv6`, so Mozilla stores the answer we give, increments the generation of the record and goes on as for any answer. A lookup of the session (`StealthSessionContextOfLookup`: effective TRR
    mode TRR-only, no server of its own, a context with a proxy) whose exit has no IPv6 finishes with the IPv4 addresses first, each family in the order it had (`StealthExitFamilyFirst`,
    StealthExitFamily.cpp:73-96, a stable partition by the rule above), as the resolver of the OS orders the answer of a host with no IPv6 route: a new `AddrInfo` built as `network.dns.preferIPv6`
    builds its own (`Build()`, `SetAddresses`), the answer as it came left alone. A lookup that is not the session's, an exit with IPv6, a record of fewer than two addresses and a
    record already in that order come back as they are, the same `AddrInfo`. Every consumer reads the order from there: the UDP socket of HTTP/3 takes the first address of the record
    (`HttpConnectionUDP::Init`, HttpConnectionUDP.cpp:265, Mozilla's line, no hook of ours), so its peer is IPv4 whenever the record has an IPv4 address.
  - The address of the CONNECT. `ChooseConnectAddress` (StealthConnectTarget.cpp:142-157, called with the user context of the connection info at :168) takes it with `StealthNextAddrOfTheExit`
    (StealthExitFamily.cpp:98-111): the record is walked with Mozilla's `GetNextAddr` (its order and its iteration, its blocklist included), and the first address
    `StealthExitHasFamilyOf` accepts is the one, so the first IPv4 address when the exit has no IPv6. A record that gave addresses and none is accepted is `NS_ERROR_CONNECTION_REFUSED`, as the retail
    refuses a name that has only an AAAA record on a host with no IPv6 (gtest `StealthConnectTarget.TheConnectOfATunnelNamesAnAddressOfAFamilyTheExitHas`); a record with no address, or any other failure, is `NS_ERROR_UNKNOWN_HOST`.
  - The peer of an HTTP/3 connection (`StealthUdpPeerRefused`, StealthIPv6Literal.cpp:123-141, hooked in `HttpConnectionUDP::InitCommon`, HttpConnectionUDP.cpp:309): an IPv6 peer is refused with
    `NS_ERROR_CONNECTION_REFUSED` when the exit has no IPv6; the peer inside a tunnel, that of a MASQUE proxy and an IPv4 peer are not judged. With the record ordered the guard meets an IPv6 peer
    on such an exit only when the record has no IPv4 address (an IPv6 literal, a name with only an AAAA record), which it keeps in its order.
  The gtest `TestStealthSessionResolver.AStandardLookupOfAContextWithoutIPv6KeepsItsFamily` runs the hook for the three families a caller gives and for another type
  of record, in a context without IPv6 and in one with it, and asserts that the family comes out as it went in; the node test
  `juggler/tests/ipv6_is_one_fact_of_the_declared_network.test.mjs` asserts that the fact of the exit is read in the resolver only inside `StealthSessionOrderOfTheExit`, never in `StealthApplySessionFlags`,
  `StealthFlagsFollowSession`, `StealthLookupGoesToSessionDoH` or `nsHostResolver.cpp`. The wrapper's dual-stack matrix reads what reaches
  the lab's DNS (`doh.types` and `preconnect.dns`: A and AAAA expected whatever the exit).
- Happy Eyeballs through the SOCKS5 proxy of the session. Mozilla gives Happy Eyeballs to a request with no proxy only: `canUseHappyEyeballs` of `nsHttpChannel::BeginConnect` is false for any
  `mProxyInfo`, and the connection info of an Alt-Svc mapping has it for `pref && !pi`. Behind the SOCKS5 proxy of a context of the session the browser resolves the origin with the DoH of the session and
  connects to the address through the proxy, as a user at the exit of the proxy connects with no proxy, so there it has Happy Eyeballs as well, and it prefers IPv4 where the exit has no IPv6. The decision is
  `HappyEyeballsThroughTheSessionProxy(proxy, attributes, origin, TRR mode)` (StealthConnectTarget.cpp:233-237), a static core written once: the proxy is SOCKS5 (`nsProxyInfo::IsSOCKS5`) and its flags do not
  leave the name to the proxy (no `TRANSPARENT_PROXY_RESOLVES_HOST`), and the lookup of the origin (its name, the attributes and the TRR mode) goes to the DoH of the session, which `SessionDoHResolves` says
  (:208-210, the one place of the rule of a lookup: it reads the roads of the session through `StealthLookupGoesToSessionDoH` and nowhere else). `SessionDoHResolvesTheOriginOf` (:215-217, the rule of a lookup of a
  connection info, which the strategy of the speculative connection and the HTTPS record of the preconnect read through `SessionTunnelAsksForHTTPSRR`) calls it too, with the name, the attributes and the TRR mode of a connection info. `StealthHappyEyeballsThroughTheSessionProxy(ci)` (:239-241) is the core
  with the proxy, the attributes, the origin and the TRR mode of `ci`. An HTTP or HTTPS proxy, SOCKS4, a MASQUE proxy, a SOCKS proxy that resolves the host, a context with no proxy in the registry, no proxy, no
  connection info and the name of the DoH server asked for with TRR disabled are false: Mozilla's value stands, so with an HTTP or HTTPS proxy Happy Eyeballs stays off as in Mozilla. Five hook lines, each Mozilla's
  own expression unchanged inside our call (the form wrap-expression), read it through three functions that add nothing of their own:
  - `StealthHappyEyeballsWithProxy(pi, originAttributes, <Mozilla's expression>)` (StealthConnectTarget.cpp:246-249) in the three places that built the flag from `pref && !pi`: `AltSvcMapping::GetConnectionInfo`
    (AlternateServices.cpp:463), `AltSvcCache::UpdateAltServiceMapping` (:939) and `Http3FirstAltSvcMapping::GetConnectionInfo` (:1188). Mozilla's value is returned as it is when it is true; otherwise the flag is
    true when the pref `network.http.happy_eyeballs_enabled` is on and the core holds for `pi` and `originAttributes`. The hooks call it before the connection info is built: `pi` and `originAttributes` are
    parameters of Mozilla's function, the ones the connection info is built from (`nsHttpConnectionInfo::Init` keeps them as they are, nsHttpConnectionInfo.cpp:92 and :98). That connection info has
    `TRR_DEFAULT_MODE` (Init, :101), and in that mode the rule of a lookup does not read the name (`RouteOfLookup`, StealthSessionResolver.cpp, reads it only with TRR disabled), so no name is passed: the core
    gets an empty name and `TRR_DEFAULT_MODE`.
  - `StealthProxyTurnsHappyEyeballsOff(mConnectionInfo, mProxyInfo)` (:251-253) in place of the condition `mProxyInfo` of `canUseHappyEyeballs` (nsHttpChannel.cpp:8365): the proxy of the request turns
    Happy Eyeballs off except when the decision holds for the connection info of the request. The rest of `canUseHappyEyeballs` is Mozilla's.
  - `StealthPreferIPv4ForTheExit(mConnInfo, ShouldPreferIPv4DueToNoIPv6Connectivity())` (:255-261) in the condition of the IPv4 preference of `HappyEyeballsConnectionAttempt::CreateHappyEyeballs`
    (HappyEyeballsConnectionAttempt.cpp:190): through that proxy the connection leaves from the exit, so the answer is that of the exit of the context (`!StealthContextHasIPv6`) and never the connectivity of this
    host; any other connection keeps Mozilla's value.
  The preconnect is the request that follows: `StealthSpeculativeConnectionOfTheProxy` gives the connection info of a speculative connection through such a proxy the same flag (StealthConnectTarget.cpp:616-618,
  `StealthHappyEyeballsWithProxy(ci->ProxyInfo(), ci->GetOriginAttributes(), false)`; the connection info of the preconnect is built by `StealthSpeculativeConnectionInfo` with no TRR mode, that is the default one), so both sit under the same hash key, and `StealthSpeculativeAsksForHTTPSRR` (:622-634) asks the connection manager for no HTTPS record for a connection info with
  Happy Eyeballs, because the attempt of Happy Eyeballs asks for it itself, as `nsHttpHandler::SpeculativeConnectInternal` has it (nsHttpHandler.cpp:2597-2603). The request of the DoH server (`TRRServiceChannel`)
  never reads the decision.
- The name of an ICE server is resolved in the context of its PeerConnection. Without it `NrIceResolver` would hold default origin attributes, so the DoH
  request of the lookup of a `stun:` or `turn:` name would be left in the default user context. The resolver holds the attributes of the
  PeerConnection (`SetOriginAttributes` / `GetOriginAttributes`, defined in our file, and the member after `vtbl_`), given by `StealthIceResolverSetContext`, an
  added line of `MediaTransportImplNicer::SetProxyConfig` after Mozilla's `if (!mIceCtx) return;` (a class local to that file, so it passes its resolver; it stays after that line: at the
  head it would read the config on the closing road too), from the load info of its proxy config, and
  read by `NrIceResolver::resolve` through `StealthIceResolverLookupAttributes(this, &attrs);`, an anchor right after Mozilla's `OriginAttributes attrs;`, which stays with the
  `AsyncResolveNative` argument as Mozilla wrote it. `StealthIceResolverAttributes`
  (dom/media/webrtc/transport/StealthIceResolverContext) keeps the user context alone, which is what the proxy depends on.
  A TURN server given by name over TCP does not go through `NrIceResolver` (in the process that gathers, that path is set only in the parent
  process): `nsSocketTransport` resolves the name itself, so `WebrtcTCPSocket::OpenWithoutHttpProxy` calls `StealthTcpSocketBorn`
  (StealthIceResolverContext.cpp, declared in nr_stealth_network.h), whose `StealthTcpNameContext` gives the transport the same
  `StealthIceResolverAttributes` of the PeerConnection's load info, after `CreateTransport` and before `Bind`, where the transport is born.
- A request made for the TLS of a page keeps the context of the page. The OCSP request of a certificate is made with the system
  principal and Mozilla copies to it only the first party domain and the private browsing id, so it left in the default context:
  outside the proxy and the resolver of the page's context. `StealthKeepRequestContext` (netwerk/ipc/StealthTRRContext) adds the userContextId to Mozilla's copy: one added line after the copies, before
  Mozilla's `SetOriginAttributes(attrs)` (the page's attributes are `OCSPRequest::mOriginAttributes`, a field of a class local to nsNSSCallbacks.cpp, so the field is passed). The TLS layered over a tunnel (an HTTPS proxy,
  an HTTP/2 tunnel) is added to its socket with default attributes by Mozilla's code, so what it asks for would already have lost the context:
  `StealthTransportContext(this, OriginAttributes())` gives it the attributes of the transport that carries it (`TLSTransportLayer` forwards
  `GetOriginAttributes` to it), as a direct connection has; Mozilla's default attributes are kept when there is none. The default context is unchanged, and the request belongs to no page, so no client route sees it.
- A channel of a context that has a proxy never goes out DIRECT because its proxy lookup failed. Mozilla fails over to DIRECT; the
  DoH channel is ended instead (`StealthTRRFailClosed`), and `StealthProxyIsMandatory` (StealthSessionResolver.cpp)
  says the same for every channel whose user context has a proxy in the registry of the roads. A context with no proxy
  keeps Mozilla's behaviour.
- The DoH prefs follow the proxies present. `juggler/TrrPrefs.js` derives them from the set of proxies the engine received (the
  browser-wide one plus every live context's) and from the road each carries (the required `road` of `Browser.setBrowserProxy`, `Browser.setContextProxy` and `Browser.setNoBrowserProxy`,
  which `SessionRoute.deriveRoad` turns into one entry, the same one that gives the UDP flag of the proxy info): with at least one proxy, three prefs are set as user values: `network.trr.exclude-etc-hosts` false,
  `network.trr.excluded-domains` and the registry of the roads `network.trr.stealth.roads`; with none, the first two are cleared and the registry carries the direct entry `*` with no kind (it is cleared while no command has decided the road
  of the browser). The engine never writes `network.trr.mode` (the DoH service stays in mode 0, the
  hook above decides per lookup); a user value of exactly 3 that an earlier version left is cleared when the provider is the core's. The registry `network.trr.stealth.roads` is the transport pref (declared by platform/prefs, empty by default):
  `*=<tokens>` for the browser as a whole, then `<decimal id>=<tokens>` for each context with a proxy of its own, ids ascending and once each; the tokens are the kind of the proxy (`http`, `socks4` or `socks5`, at most one: an entry with a kind is a proxied road,
  one without is the direct line), the forms the proxy accepts in a tunnel (`name`, `address`, `port80`), the families of the exit (`v4`, `v6`: the core measures the exit and sends them in the `road` of the command) and `udp`; a context that ended keeps its entry as its record said.
  The session resolver reads it through `StealthContextHasProxy` (an entry of the context, or `*` when it has none of its own, with a kind of proxy), and `StealthExitFamily` reads the families of an entry of a context's own that has a kind of proxy (the browser-wide proxy is never one: the exit of the launch is the declaration's, and its IPv4 the
  variable `STEALTHFOX_EXIT_HAS_NO_IPV4`, which the core writes and the engine reads in C++): the order of a DNS record, the address of a CONNECT, and the name of the DoH server: on an exit
  without IPv4 the CONNECT names the server and the proxy filter of Juggler leaves the name to the proxy (the answer of `StealthNameGoesToTheProxy` in `netwerk/base/StealthRoute.cpp` for the DoH server, a pure function of the entry of the road, asked through `nsIJugglerExitReflex.nameGoesToTheProxy`). A malformed value counts as a proxy for every context
  in the session resolver (no lookup goes to the system resolver, no channel goes out DIRECT) and as no entry for the exit families. The write order: turning
  on or changing, `network.trr.exclude-etc-hosts` and `network.trr.excluded-domains` first and the registry last, so the names and the families of a context are in place before the pref says the context is proxied; turning off, the registry goes first, then the other two. The
  provider (`network.trr.uri`, `network.trr.bootstrapAddr`) is the core's: the engine neither writes nor clears it, and turning DoH on while
  `network.trr.uri` is empty throws before any write, so the proxy command is refused and the previous proxy restored.
  `TargetRegistry` recomputes them at `Browser.setBrowserProxy` / `setNoBrowserProxy` (before the held channels are released),
  `BrowserContext.setProxy` and the end of a context.
- The warnings that explain a hang reach stderr. The no-decision, failed-answer and hold-not-registered warnings go through `say()`
  (`juggler/Say.js`, owned by automation/juggler), which writes with `printStderr`: no pref, nothing a page reads, never throws, so
  an official build (`browser.dom.window.dump.enabled` false) shows them.
- Credentials of an http/https session proxy. `TRRServiceChannel` has no auth provider, so the 407 on the DoH CONNECT would never be
  answered: the channel is seeded with a preemptive `Proxy-Authorization` Basic header (UTF-8 bytes of user:pass) built from the
  nsIProxyInfo in `SessionRoute.js`. SOCKS keeps it empty: its credentials travel in the handshake.
- No channel before the proxy is decided (Juggler files, owned by automation/juggler). The proxy filter starts pending: channels asked
  before the first `Browser.setBrowserProxy` / `Browser.setNoBrowserProxy` wait unanswered (DoH lookups come through the same filter),
  and a proxy that cannot be expressed throws and leaves them pending. The NetworkObserver exists only from final-ui-startup, so
  `juggler/EarlyProxyHold.js` registers the hold filter at command-line-startup, once the pipe flag is known, and the NetworkObserver
  adopts it (one registration; without the flag nothing is registered). `TargetRegistry.roadOfSession` answers {decided, proxy}:
  the pingsender at exit does not start while the session is undecided (a null record means DIRECT).

## Hooks in Mozilla files

Every hook is one line with the marker, in a form of the contract; HOOKS.json lists them and names the test of each.

- `netwerk/dns/TRR.cpp`: an include of ours after Mozilla's; an anchor right after the check of the channel Mozilla makes,
  `if (StealthTRRApplyContext(mOriginSuffix, channel, &rv)) return rv;` (the channel is made in two places, so no expression wrap covers both; the
  suffix is the field `mOriginSuffix`, passed instead of a `friend`); and the pref operand of the cached-connection-info condition wrapped by
  `StealthTRRConnInfoUsable(mOriginSuffix, ...)` (one of Mozilla's lines rewritten). Our source is `netwerk/dns/StealthTRRRequest.{h,cpp}`, registered in `netwerk/dns/moz.build`.
- `netwerk/protocol/http/TRRServiceChannel.cpp`: an include; the lookup is `NS_SUCCEEDED(StealthTRRServiceProxyLookup(this, ResolveProxy()))` (one line rewritten),
  the answer an anchor after `nsresult rv;` in `OnProxyAvailable`, the connection info and the alternative service mapping take
  `StealthTRRConnectionAttributes(this, OriginAttributes())` in place of the default attributes (two lines rewritten); the proxy lookup of
  `ResolveProxy` is Mozilla's call of `ProxyConfigLookup::Create`, preceded by an anchor, `StealthSetTRRLookupContext(this);`, on the statement before (the context is that of the channel's load info; no
  argument is added to Mozilla's call).
- `netwerk/protocol/http/nsHttpChannel.cpp`: an include; `NS_SUCCEEDED(StealthChannelProxyLookup(this, ResolveProxy()))` (one line rewritten) and an
  anchor `if (StealthChannelOnProxyAnswer(this, status, pi)) return NS_OK;` after `nsresult rv;` in `OnProxyAvailable`; in `BeginConnect`, the condition of `canUseHappyEyeballs`, Mozilla's `if (mProxyInfo)`, is
  `if (StealthProxyTurnsHappyEyeballsOff(mConnectionInfo, mProxyInfo))` (nsHttpChannel.cpp:8365, one line rewritten: Mozilla's `mProxyInfo` is the second argument and the `return false;` under it is Mozilla's; the
  declaration comes through the include of `StealthConnectTarget.h` in `nsHttpConnectionInfo.h`).
- `netwerk/protocol/http/AlternateServices.cpp` and `netwerk/protocol/http/HappyEyeballsConnectionAttempt.cpp` (Happy Eyeballs through the SOCKS5 proxy of the session; no include of ours: the declarations come through
  `nsHttpConnectionInfo.h`): in `AltSvcMapping::GetConnectionInfo` (:463) and `Http3FirstAltSvcMapping::GetConnectionInfo` (:1188) the argument of `SetHappyEyeballsEnabled` and in
  `AltSvcCache::UpdateAltServiceMapping` (:939) the condition of the `if` are `StealthHappyEyeballsWithProxy(pi, originAttributes, StaticPrefs::network_http_happy_eyeballs_enabled() && !pi)`, Mozilla's expression unchanged inside our call
  with the proxy and the attributes the connection info is built from in front, both parameters of the function (no local of Mozilla's is added; three lines rewritten); in `HappyEyeballsConnectionAttempt::CreateHappyEyeballs` the condition of the IPv4 preference is
  `StealthPreferIPv4ForTheExit(mConnInfo, ShouldPreferIPv4DueToNoIPv6Connectivity())` (HappyEyeballsConnectionAttempt.cpp:190, one line rewritten: Mozilla's call is the second argument, and `!ent->PreferenceKnown() &&` stays in front of it).
- `netwerk/base/nsIOService.cpp`: an include of ours in a block after Mozilla's and a guard, the first statement of
  `IOServiceProxyCallback::OnProxyAvailable`: `if (StealthSpeculativeThroughProxy(channel, pi, status, mCallbacks, mOriginAttributes)) return NS_OK;`.
- `netwerk/protocol/http/` (the tunnel to the resolved address): `Http2StreamTunnel.cpp` and `nsHttpConnection.cpp` each have an
  include of ours in a block after Mozilla's and one rewritten line where the host of the CONNECT is chosen (`GenerateHeaders`,
  `MakeConnectString`): `StealthConnectHost(...)` wraps Mozilla's own expression, which it returns as it is when the connection info holds no literal;
  `nsHttpConnectionInfo.h` has the include, the accessor `StealthConnectLiteralOf()` and the member `mStealthConnectLiteral`;
  `nsHttpConnectionInfo.cpp` has one anchor in `Clone`, `StealthConnectCarryLiteral(this, clone);`, after Mozilla's last copy of a field and before its
  `MOZ_ASSERT(clone->Equals(this))`, and one rewritten line in `HostIsLocalIPLiteral`, where `StealthConnectSiteHost(this, ...)` wraps Mozilla's
  expression; `DnsAndConnectSocket.cpp` has an include and one rewritten line in `SetupStreams`, where `StealthConnectDisablesRfc1918(ci, ...)` wraps
  the condition of `DISABLE_RFC1918`; `nsHttpConnectionMgr.cpp` has an include and two guards, the first statement of `ProcessNewTransaction` and of
  `DoSpeculativeConnectionInternal`; `moz.build` lists `StealthConnectTarget.cpp`. Our source is `netwerk/protocol/http/StealthConnectTarget.{h,cpp}`.
- `dom/media/webrtc/transport/nriceresolver.{h,cpp}`, `dom/media/webrtc/jsapi/MediaTransportHandler.cpp`: the resolver's origin attributes (the member after `vtbl_`, the two
  declarations of its accessors, defined in our file) and `StealthIceResolverSetContext(mDNSResolver, aProxyConfig);` after Mozilla's check of the ICE context in `SetProxyConfig`; the
  attributes of `resolve` are filled by `StealthIceResolverLookupAttributes(this, &attrs);` right after Mozilla's `OriginAttributes attrs;` (no Mozilla line rewritten);
  `dom/media/webrtc/transport/common.build` (fingerprint/webrtc/declared-network) lists our source.
- `dom/media/webrtc/transport/ipc/WebrtcTCPSocket.cpp` (owned by network/proxy-udp): the origin attributes of the PeerConnection on the
  transport of a TURN-over-TCP name are set inside `StealthTcpSocketBorn`, the one call at the bind (tagged
  fingerprint/webrtc/declared-network, which owns the bind address it also answers); its declaration is in
  `dom/media/webrtc/transport/nr_stealth_network.h`, which that file already includes.
- `security/manager/ssl/nsNSSCallbacks.cpp`: an include and `StealthKeepRequestContext(mOriginAttributes, attrs);` after Mozilla's two copies (an added line; Mozilla's `SetOriginAttributes(attrs)` is unchanged).
- `netwerk/protocol/http/TLSTransportLayer.cpp`: an include, and the origin attributes argument of `AddToSocket` is
  `StealthTransportContext(this, OriginAttributes())` (one of Mozilla's lines rewritten: the wrong value is that argument).
- `toolkit/components/url-classifier/`: the Safe Browsing completion (gethash) of a page load is requested in the context of that
  page. `nsUrlClassifierDBService.cpp` opens a lookup-context scope from the page's principal in `Classify`, after the check of the permission (no test of `Classify` fixes an earlier place; helpers in
  netwerk/ipc/StealthTRRContext), keeps the context in a member after `mCallback`, and the completion callback answers it through a `userContextId` attribute
  (`nsIUrlClassifierHashCompleter.idl`, after `completionV4`); `UrlClassifierHashCompleter.sys.mjs` hands a completion of a non-default context to
  the completer of that context (its channel gets the context through `stealthApplyContext(channel, this)`, an anchor after Mozilla's assignment of the channel's attributes: the request's `completer` is read in our function) (`StealthHashCompleterContext.sys.mjs`, registered in `moz.build` after the list of Mozilla's modules), whose channel carries that
  context: contexts never share a request, the default context is Mozilla's code; `tests/unit/xpcshell.toml` lists its test at the end.
- `toolkit/profile/moz.build`: one line, `DEFINES["MOZ_PROXY_BYPASS_PROTECTION"] = True`, after the list of sources. `nsProfileLock.cpp` is Mozilla's: the lookup of the machine's own
  host name in the Unix symlink lock (made at start-up, before any proxy is decided, through the system resolver) is already under that symbol, so the signature keeps 127.0.0.1.
  Only `nsProfileLock.cpp` reads the symbol in that directory (guarded by a test); the global option, which also changes a pref and the file picker, is not taken.
- `netwerk/dns/nsHostResolver.cpp`: an include and the two first statements `StealthApplySessionFlags(..., type, &flags, &af);` (a notice each: the flags and the family are the lookup's own `flags` and `af`, passed by address); the guard `if (StealthSessionRetryTRR(...)) return DoRetryTRR(aAddrRec);` as the first statement of `MaybeRetryTRRLookup` (:1411); and in `CompleteLookupLocked`, the line after `RefPtr<AddrInfo> newRRSet(aNewRRSet);`, `newRRSet = StealthSessionOrderOfTheExit(rec->mEffectiveTRRMode, rec->mTrrServer, rec->originSuffix, newRRSet);` (:1520, an added assignment, with Mozilla's own value as its last argument: before Mozilla compares the answer with the record, stores it and orders it by `network.dns.preferIPv6`); `netwerk/dns/moz.build`: our sources.
- `toolkit/components/parentalcontrols/nsParentalControlsServiceWin.cpp`: an include and the guard `if (StealthParentalControlsDeclared()) return;` as the first statement of the constructor
  (the Default, Cocoa and Android files are Mozilla's: those OSes are never the persona, or read no host).
- `modules/libpref/init/StaticPrefList.yaml` is not hooked for the timeout of a DoH request: `network.trr.request_timeout_ms` is Mozilla's 1500. A DoH request of a record of the session takes the TRR-only timeout (`network.trr.request_timeout_mode_trronly_ms`, 30000 in the tag) because `TRRService::GetRequestTimeout` reads the mode of the request (the wrap of `mMode`), inside the scope `TRR::SendHTTPRequest` opens; a proxied lookup is TRR_ONLY per request in global mode 0.
- `modules/libpref/init/StaticPrefList.yaml` (the file is owned by fingerprint/webgpu/adapter-declaration), `network.trr.exclude-etc-hosts`: the value line is false; the host's hosts file is never read, not even at start-up.
- Hooks of this feature in files another folder owns (a file has one owner): `netwerk/base/TRRLoadInfo.cpp`
  (automation/navigation; the folder network/doh owns its lines) and `netwerk/base/TRRLoadInfo.h` (one line, `friend struct StealthLoadInfoAccess;` after the constructor, the access that lets our clone read the origin attributes), `netwerk/ipc/ProxyConfigLookup.cpp`, `ProxyConfigLookupChild.cpp`, `PSocketProcess.ipdl`, `SocketProcessParent.{h,cpp}`,
  `netwerk/ipc/moz.build` (network/proxy-udp: the message `StealthProxyLookupOrigin` of the context sits next to the message of the load info, one line each:
  `StealthEnterTRRLookupContext();` first in `Create`, `StealthApplyTRRLookupContext(channel, &rv)` after Mozilla's channel creation in `DoProxyResolve`,
  `StealthSendTRRLookupContext(socketChild);` right before the constructor in `ProxyConfigLookupChild::Create`, the declaration of `RecvStealthProxyLookupOrigin`
  (defined in `StealthTRRContext.cpp`) and `StealthTakeParkedTRRLookupContext(this);` first in `RecvPProxyConfigLookupConstructor`),
  `netwerk/test/gtest/moz.build` (network/socks). Their lines are tagged `STEALTH-HOOK(network/doh)`. `Browser.setContextProxy` carries the field `v6` (Protocol.js, BrowserHandler.js, TargetRegistry.js, which automation/juggler owns). The Juggler files of the pending
  filter (NetworkObserver.js, TargetRegistry.js, Protocol.js, BrowserHandler.js, Juggler.js, SessionRoute.js) belong to automation/juggler.

## Our own files

- `netwerk/ipc/StealthTRRContext.{h,cpp}`, `toolkit/components/parentalcontrols/StealthParentalControls.h`,
  `netwerk/dns/StealthSessionResolver.{h,cpp}`, `netwerk/dns/StealthTRRRequest.{h,cpp}`, `netwerk/protocol/http/StealthConnectTarget.{h,cpp}`, `netwerk/test/gtest/{TestStealthTRRContext,TestStealthSessionResolver,TestStealthConnectTarget}.cpp`,
  `dom/media/webrtc/transport/StealthIceResolverContext.{h,cpp}`, `dom/media/webrtc/transport/test/gtest/TestStealthIceResolverContext.cpp`, `juggler/EarlyProxyHold.js`, `juggler/TrrPrefs.js`, and the node tests above.
