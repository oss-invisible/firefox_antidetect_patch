# network/route

Category: build
Prefs: network.trr.stealth.roads (read by `StealthRoadOf`; declared by platform/prefs, written by juggler/TrrPrefs.js: network/doh)
Test: StealthRoute.* (netwerk/test/gtest/TestStealthRoute.cpp: TheRoadOfAContextIsItsOwnEntryElseTheBrowserWideOne,
AMalformedListGivesNoRoadToAnyContext,
AMalformedValueIsToldApartFromNoEntryAndFromTheEmptyValue, EachKindTokenGivesItsProxyAndNoTokenGivesTheDirectLine,
TheFormsOfTheDirectLineAreNeitherAskedNorForbidden, TheAnswerSaysWhetherItIsTheOwnEntryOfTheContext, AFullRoadSendsTheAddress, ANamesOnlyRoadSendsTheNameAfterOurLookup,
TheDoHServerGoesByItsAddressOnlyWhereTheExitHasIPv4, PlainHttpTakesTheAbsoluteFormOnlyWhereTheTunnelToPort80IsRefused,
TheLineHasUdpWholeOrNone, TheFamiliesAreThoseOfTheExit, WithoutAProxyTheSystemResolvesAsTheRetail, AnAddressDestinationGoesAsWritten,
ASocksRoadThatAcceptsAddressesDoesNotWaitForOurLookup, TheKindOfTheProxyComesFromTheEntryOfTheRoad,
AProxyThatWasNotMeasuredGoesByName, AnUnmeasuredSocks4GoesByItsIPv4AddressAsTheRetail; each test carries its negative control: the same
input with one fact of the road flipped gives the other outcome)

## What it does

One rule says how a destination is reached through a road: `StealthRouteFor` in `netwerk/base/StealthRoute.h`. A road is the record
the core measures for one proxy, or for the direct line: the forms of destination the proxy accepts in a tunnel (a name, an address, the
port 80) and what the exit behind it has (IPv4, IPv6, UDP whole or none). With no proxy the system resolves, as the retail does. With a
proxy the session's own DNS over HTTPS resolves; the connection to a name waits for that lookup; the proxy receives an address only when
the road accepts addresses and the exit has that family, and the name otherwise, decided per road and never per destination; a SOCKS4
proxy never receives a name (the retail resolves and sends the IPv4 address) and no IPv6 address; a road of a proxy on which no form was
measured is valid and takes what the retail sends to that kind of proxy; the DoH server is a destination like the others, whose one
bootstrap address is IPv4; datagrams go only through a SOCKS5 relay of a line with UDP whole; an http:// request takes Mozilla's
absolute form on an HTTP proxy only where the road refuses a tunnel to port 80.
`StealthRoadFrom` reads the road of a context from the text of the registry of the roads, strictly: one malformed entry gives no road
to any context; `StealthRoadOf` reads the registry from the pref `network.trr.stealth.roads`. `StealthRouteOfConnection` (`netwerk/protocol/http/StealthConnectTarget.cpp`, network/doh) calls `StealthRouteFor` for the road of the user context of a connection, and `StealthNameGoesToTheProxy` calls it for the entry of one record.

## Hooks in Mozilla files

- `netwerk/base/moz.build` (UNIFIED_SOURCES of netwerk/base, after the StealthSocksCredentials.cpp line of network/socks, already-hook):
  registers StealthRoute.cpp.

## Our own files

- `netwerk/base/StealthRoute.cpp`
- `netwerk/base/StealthRoute.h`
- `netwerk/test/gtest/TestStealthRoute.cpp`
