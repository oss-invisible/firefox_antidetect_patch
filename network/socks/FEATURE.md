# network/socks

Category: other
Prefs: none
Test: none of its own: the folder has no behaviour; the gtests its list builds are run by the gtest job, and each is named by the folder whose hook it tests

## What it does

It holds `netwerk/test/gtest/stealth.build`, the list of the gtests of the engine's own network code (the SOCKS5 UDP layer and its pool, the DoH context,
the session resolver, the IPv6 literal rule and the others). One line of Mozilla's `netwerk/test/gtest/moz.build` includes it, so a new test of the network
line adds a line here and none in a file of Mozilla.

## Hooks in Mozilla files

None.

## Our own files

- `netwerk/test/gtest/stealth.build`.
