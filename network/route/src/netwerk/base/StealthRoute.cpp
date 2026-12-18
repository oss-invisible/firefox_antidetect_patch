/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthRoute.h"

#include <string.h>

#include <iterator>

#include "nsString.h"
#include "nsTArray.h"

namespace mozilla::net {

namespace {

// One token of an entry and the field of the road it sets.
struct StealthRoadToken {
  const char* mWord;
  bool StealthRoad::* mField;
};

constexpr StealthRoadToken kStealthRoadTokens[] = {
    {"name", &StealthRoad::mName},   {"address", &StealthRoad::mAddress},
    {"port80", &StealthRoad::mPort80}, {"v4", &StealthRoad::mV4},
    {"v6", &StealthRoad::mV6},       {"udp", &StealthRoad::mUdp},
};

// The key of an entry: "*", or a decimal uint32 in its one canonical spelling
// (digits only, no sign, no leading zero except "0" itself, at most
// 4294967295). Sets *aStar for "*" and *aId otherwise.
bool StealthRoadParseKey(const char* aBegin, const char* aEnd, bool* aStar,
                         uint32_t* aId) {
  size_t length = aEnd - aBegin;
  if (length == 0) {
    return false;
  }
  if (length == 1 && *aBegin == '*') {
    *aStar = true;
    return true;
  }
  if (length > 10 || (length > 1 && *aBegin == '0')) {
    return false;
  }
  uint64_t value = 0;
  for (const char* c = aBegin; c < aEnd; ++c) {
    if (*c < '0' || *c > '9') {
      return false;
    }
    value = value * 10 + uint64_t(*c - '0');
  }
  if (value > UINT32_MAX) {
    return false;
  }
  *aStar = false;
  *aId = uint32_t(value);
  return true;
}

// The tokens of an entry, split on ",": each one a known word, none twice, none
// empty. Sets the fields of *aRoad.
bool StealthRoadParseTokens(const char* aBegin, const char* aEnd,
                            StealthRoad* aRoad) {
  bool seen[std::size(kStealthRoadTokens)] = {};
  const char* p = aBegin;
  for (;;) {
    const char* comma = static_cast<const char*>(memchr(p, ',', aEnd - p));
    const char* tokenEnd = comma ? comma : aEnd;
    size_t length = tokenEnd - p;
    bool known = false;
    for (size_t i = 0; i < std::size(kStealthRoadTokens); ++i) {
      const char* word = kStealthRoadTokens[i].mWord;
      if (length == strlen(word) && !memcmp(p, word, length)) {
        if (seen[i]) {
          return false;
        }
        seen[i] = true;
        aRoad->*(kStealthRoadTokens[i].mField) = true;
        known = true;
        break;
      }
    }
    if (!known) {
      return false;
    }
    if (!comma) {
      return true;
    }
    p = comma + 1;
  }
}

// One entry: key "=" tokens. An exit has a family and a road accepts a form.
bool StealthRoadParseEntry(const char* aBegin, const char* aEnd, bool* aStar,
                           uint32_t* aId, StealthRoad* aRoad) {
  const char* equals =
      static_cast<const char*>(memchr(aBegin, '=', aEnd - aBegin));
  if (!equals) {
    return false;
  }
  if (!StealthRoadParseKey(aBegin, equals, aStar, aId) ||
      !StealthRoadParseTokens(equals + 1, aEnd, aRoad)) {
    return false;
  }
  return (aRoad->mV4 || aRoad->mV6) && (aRoad->mName || aRoad->mAddress);
}

}  // namespace

mozilla::Maybe<StealthRoad> StealthRoadFrom(const nsACString& aRoads,
                                            uint32_t aUserContextId) {
  const char* p = aRoads.BeginReading();
  const char* end = p + aRoads.Length();
  mozilla::Maybe<StealthRoad> own;
  mozilla::Maybe<StealthRoad> browserWide;
  bool seenBrowserWide = false;
  AutoTArray<uint32_t, 8> seenIds;
  // The whole value is read before anything is answered: one malformed entry,
  // wherever it is, gives no road to any context.
  for (;;) {
    const char* semicolon =
        static_cast<const char*>(memchr(p, ';', end - p));
    const char* entryEnd = semicolon ? semicolon : end;
    bool star = false;
    uint32_t id = 0;
    StealthRoad road;
    if (!StealthRoadParseEntry(p, entryEnd, &star, &id, &road)) {
      return mozilla::Nothing();
    }
    if (star) {
      if (seenBrowserWide) {
        return mozilla::Nothing();
      }
      seenBrowserWide = true;
      browserWide = mozilla::Some(road);
    } else {
      if (seenIds.Contains(id)) {
        return mozilla::Nothing();
      }
      seenIds.AppendElement(id);
      if (id == aUserContextId) {
        own = mozilla::Some(road);
      }
    }
    if (!semicolon) {
      break;
    }
    p = semicolon + 1;
  }
  return own.isSome() ? own : browserWide;
}

StealthRouteProxy StealthRouteProxyOf(const nsACString& aProxyType) {
  if (aProxyType.EqualsLiteral("http") || aProxyType.EqualsLiteral("https")) {
    return StealthRouteProxy::kHttp;
  }
  if (aProxyType.EqualsLiteral("socks")) {
    return StealthRouteProxy::kSocks5;
  }
  if (aProxyType.EqualsLiteral("socks4")) {
    return StealthRouteProxy::kSocks4;
  }
  return StealthRouteProxy::kNone;
}

StealthRoute StealthRouteFor(StealthRouteProxy aProxy, const StealthRoad& aRoad,
                             StealthRouteDestination aDestination) {
  StealthRoute route;
  route.mFamilyV4 = aRoad.mV4;
  route.mFamilyV6 = aRoad.mV6;
  if (aProxy == StealthRouteProxy::kNone) {
    // The direct line, as the retail: the system resolves, nothing waits, the
    // proxy receives nothing, datagrams go. The destination does not matter.
    route.mUdp = true;
    return route;
  }
  route.mResolver = StealthRouteResolver::kSessionDoH;
  route.mAddressV4 = aRoad.mAddress && aRoad.mV4;
  route.mAddressV6 = aRoad.mAddress && aRoad.mV6;
  route.mUdp = aProxy == StealthRouteProxy::kSocks5 && aRoad.mUdp;
  route.mHttpAbsoluteForm = aProxy == StealthRouteProxy::kHttp && !aRoad.mPort80;
  switch (aDestination) {
    case StealthRouteDestination::kName:
      // Decided per road, never per destination, on SOCKS and HTTP alike.
      route.mHoldForLookup = true;
      route.mNameToProxy = !aRoad.mAddress;
      break;
    case StealthRouteDestination::kAddress:
      // The literal goes as written; on a names-only road the proxy refuses it
      // and Mozilla's own error stays.
      route.mHoldForLookup = false;
      route.mNameToProxy = false;
      break;
    case StealthRouteDestination::kTheDoHServer:
      // The DoH channel does not wait for the DoH. Its bootstrap is one IPv4
      // literal: an exit without IPv4, or a road that refuses addresses,
      // reaches it by name.
      route.mHoldForLookup = false;
      route.mNameToProxy = !(aRoad.mAddress && aRoad.mV4);
      break;
  }
  return route;
}

}  // namespace mozilla::net
