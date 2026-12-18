/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthExitFamily.h"

#include <stdlib.h>
#include <string.h>

#include "StealthSessionResolver.h"
#include "mozilla/StaticPrefs_network.h"
#include "mozilla/net/DNS.h"
#include "nsIDNSRecord.h"
#include "nsString.h"
#include "nsTArray.h"
#ifdef MOZ_WEBRTC
#  include "transport/nr_stealth_network.h"
#endif

namespace mozilla::net {

bool StealthLaunchHasIPv6From(const char* aDeclaration) {
#ifdef MOZ_WEBRTC
  int has = 0;
  if (nr_stealth_declared_has_ipv6(aDeclaration, &has)) {
    return true;
  }
  return has != 0;
#else
  (void)aDeclaration;
  return true;
#endif
}

bool StealthLaunchHasIPv4From(const char* aHasNoIPv4) {
  // The exit has IPv4 unless the launch says it has none, in the one word "1":
  // an absent variable, or any other value, is an exit with IPv4.
  return !(aHasNoIPv4 && !strcmp(aHasNoIPv4, "1"));
}

namespace {

struct StealthLaunchFacts {
  bool mHasIPv4;
  bool mHasIPv6;
};

const StealthLaunchFacts& StealthLaunchExit() {
  // The environment of a process does not change after its start, and the
  // child processes of the browser inherit it.
  static const StealthLaunchFacts sFacts = [] {
    // Two facts, two variables: the IPv6 of the exit is read from the declared
    // network of WebRTC, the IPv4 of the exit from its own variable.
    const char* declaration = getenv("STEALTHFOX_WEBRTC_NETWORK");
    const char* hasNoIPv4 = getenv("STEALTHFOX_EXIT_HAS_NO_IPV4");
    return StealthLaunchFacts{StealthLaunchHasIPv4From(hasNoIPv4),
                              StealthLaunchHasIPv6From(declaration)};
  }();
  return sFacts;
}

}  // namespace

bool StealthLaunchExitHasIPv6() { return StealthLaunchExit().mHasIPv6; }

bool StealthExitHasIPv6(uint32_t aUserContextId,
                        const nsACString& aContextsWithProxy,
                        const nsACString& aContextsWithoutIPv6,
                        bool aLaunchHasIPv6) {
  // Both lists hold ids: the "*" of the first one is the proxy of the launch,
  // which is no context's own, and a "*" in the second one means nothing.
  if (StealthContextIsListed(aUserContextId, aContextsWithProxy)) {
    return !StealthContextIsListed(aUserContextId, aContextsWithoutIPv6);
  }
  return aLaunchHasIPv6;
}

bool StealthContextHasIPv6(uint32_t aUserContextId) {
  nsAutoCString withProxy;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    withProxy = *declared;
  }
  nsAutoCString withoutIPv6;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts_without_ipv6();
    withoutIPv6 = *declared;
  }
  return StealthExitHasIPv6(aUserContextId, withProxy, withoutIPv6,
                            StealthLaunchExitHasIPv6());
}

bool StealthLaunchExitHasIPv4() { return StealthLaunchExit().mHasIPv4; }

bool StealthExitHasIPv4(uint32_t aUserContextId,
                        const nsACString& aContextsWithProxy,
                        const nsACString& aContextsWithoutIPv4,
                        bool aLaunchHasIPv4) {
  if (StealthContextIsListed(aUserContextId, aContextsWithProxy)) {
    return !StealthContextIsListed(aUserContextId, aContextsWithoutIPv4);
  }
  return aLaunchHasIPv4;
}

bool StealthContextHasIPv4(uint32_t aUserContextId) {
  nsAutoCString withProxy;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts();
    withProxy = *declared;
  }
  nsAutoCString withoutIPv4;
  {
    auto declared = StaticPrefs::network_trr_stealth_contexts_without_ipv4();
    withoutIPv4 = *declared;
  }
  return StealthExitHasIPv4(aUserContextId, withProxy, withoutIPv4,
                            StealthLaunchExitHasIPv4());
}

bool StealthExitHasFamilyOf(const NetAddr& aAddr, bool aExitHasIPv4,
                            bool aExitHasIPv6) {
  return (aAddr.raw.family == AF_INET && aExitHasIPv4) ||
         (aAddr.raw.family == AF_INET6 && aExitHasIPv6);
}

bool StealthExitFamilyFirst(const nsTArray<NetAddr>& aAddrs, bool aExitHasIPv4,
                            bool aExitHasIPv6, nsTArray<NetAddr>* aOut) {
  nsTArray<NetAddr> ordered(aAddrs.Length());
  bool changed = false;
  bool sawOther = false;
  for (const NetAddr& addr : aAddrs) {
    if (StealthExitHasFamilyOf(addr, aExitHasIPv4, aExitHasIPv6)) {
      ordered.AppendElement(addr);
      changed = changed || sawOther;
    } else {
      sawOther = true;
    }
  }
  if (!changed) {
    return false;
  }
  for (const NetAddr& addr : aAddrs) {
    if (!StealthExitHasFamilyOf(addr, aExitHasIPv4, aExitHasIPv6)) {
      ordered.AppendElement(addr);
    }
  }
  *aOut = std::move(ordered);
  return true;
}

nsresult StealthNextAddrOfTheExit(nsIDNSAddrRecord* aRecord, uint16_t aPort,
                                  bool aExitHasIPv4, bool aExitHasIPv6,
                                  NetAddr* aAddr) {
  bool any = false;
  nsresult rv = NS_ERROR_NOT_AVAILABLE;
  NetAddr addr;
  while (NS_SUCCEEDED(rv = aRecord->GetNextAddr(aPort, &addr))) {
    any = true;
    if (StealthExitHasFamilyOf(addr, aExitHasIPv4, aExitHasIPv6)) {
      *aAddr = addr;
      return NS_OK;
    }
  }
  return any ? NS_ERROR_CONNECTION_REFUSED : rv;
}

}  // namespace mozilla::net
