/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The one rule of how a destination is reached through a road: the reading of
// the registry of the roads, the kind of a proxy from Mozilla's type string and
// the rule itself. All of it is pure, so the tests are tables: no pref, no
// service, no wait, no thread. Each test carries its own negative control: the
// same input with one fact flipped, and the other outcome asserted in the same
// test.

#include "../../base/StealthRoute.h"

#include <initializer_list>

#include "gtest/gtest.h"
#include "mozilla/Maybe.h"
#include "nsString.h"

using namespace mozilla::net;

namespace {

StealthRoad StealthTestRoad(bool aName, bool aAddress, bool aPort80, bool aV4,
                            bool aV6, bool aUdp) {
  StealthRoad road;
  road.mName = aName;
  road.mAddress = aAddress;
  road.mPort80 = aPort80;
  road.mV4 = aV4;
  road.mV6 = aV6;
  road.mUdp = aUdp;
  return road;
}

// A proxy that accepts every form, and an exit with both families and UDP.
StealthRoad StealthTestFullRoad() {
  return StealthTestRoad(true, true, true, true, true, true);
}

// A proxy that accepts only names (and the port 80), with an IPv4 exit.
StealthRoad StealthTestNamesRoad() {
  return StealthTestRoad(true, false, true, true, false, false);
}

StealthRoute StealthTestRouteOf(StealthRouteProxy aProxy,
                                const StealthRoad& aRoad,
                                StealthRouteDestination aDestination) {
  return StealthRouteFor(aProxy, aRoad, aDestination);
}

mozilla::Maybe<StealthRoad> StealthTestRoadOf(const char* aRoads,
                                              uint32_t aId) {
  return StealthRoadFrom(nsDependentCString(aRoads), aId);
}

constexpr StealthRouteProxy kStealthTestTunnelProxies[] = {
    StealthRouteProxy::kSocks5, StealthRouteProxy::kHttp};

constexpr StealthRouteDestination kStealthTestDestinations[] = {
    StealthRouteDestination::kName, StealthRouteDestination::kAddress,
    StealthRouteDestination::kTheDoHServer};

}  // namespace

TEST(StealthRoute, TheRoadOfAContextIsItsOwnEntryElseTheBrowserWideOne)
{
  const char* roads =
      "*=name,v4;5=address,v6;0=name,address,port80,v4,v6,udp;"
      "4294967295=v4,address";

  // The own entry wins, and it is not merged with the browser-wide one: the
  // browser-wide road accepts a name and has IPv4, the own one neither.
  mozilla::Maybe<StealthRoad> own = StealthTestRoadOf(roads, 5);
  ASSERT_TRUE(own.isSome());
  EXPECT_FALSE(own->mName);
  EXPECT_TRUE(own->mAddress);
  EXPECT_FALSE(own->mPort80);
  EXPECT_FALSE(own->mV4);
  EXPECT_TRUE(own->mV6);
  EXPECT_FALSE(own->mUdp);

  // Another id falls back to the entry "*".
  mozilla::Maybe<StealthRoad> other = StealthTestRoadOf(roads, 6);
  ASSERT_TRUE(other.isSome());
  EXPECT_TRUE(other->mName);
  EXPECT_FALSE(other->mAddress);
  EXPECT_TRUE(other->mV4);
  EXPECT_FALSE(other->mV6);

  // The ends of the range of an id work, and the order of the tokens does not
  // matter.
  mozilla::Maybe<StealthRoad> zero = StealthTestRoadOf(roads, 0);
  ASSERT_TRUE(zero.isSome());
  EXPECT_TRUE(zero->mName && zero->mAddress && zero->mPort80 && zero->mV4 &&
              zero->mV6 && zero->mUdp);
  mozilla::Maybe<StealthRoad> last = StealthTestRoadOf(roads, 4294967295u);
  ASSERT_TRUE(last.isSome());
  EXPECT_FALSE(last->mName);
  EXPECT_TRUE(last->mAddress);
  EXPECT_TRUE(last->mV4);

  // Without an entry "*" and without an own entry there is no road; the control
  // is the same value with an entry "*" added, which gives the other id one.
  EXPECT_TRUE(StealthTestRoadOf("5=name,v4", 5).isSome());
  EXPECT_TRUE(StealthTestRoadOf("5=name,v4", 6).isNothing());
  EXPECT_TRUE(StealthTestRoadOf("5=name,v4;*=address,v6", 6).isSome());
}

TEST(StealthRoute, AMalformedListGivesNoRoadToAnyContext)
{
  struct Case {
    const char* mMalformed;
    // The same value with the one fault mended.
    const char* mMended;
    uint32_t mMendedId;
  };
  const Case cases[] = {
      // The value is empty.
      {"", "1=name,v4", 1},
      // An entry with no "=".
      {"1;2=name,v4", "1=name,v4;2=name,v4", 1},
      // A key that is not an id.
      {"=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"-1=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"+1=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"01=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"4294967296=name,v4;2=name,v4", "4294967295=name,v4;2=name,v4",
       4294967295u},
      {"99999999999=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1x=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"**=name,v4;2=name,v4", "*=name,v4;2=name,v4", 7},
      // A token that is not one of the six.
      {"1=name,v4,bogus;2=name,v4", "1=name,v4,udp;2=name,v4", 1},
      {"1=Name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      // A token twice.
      {"1=name,name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      // A key twice, the browser-wide one too.
      {"1=name,v4;1=address,v6;2=name,v4", "1=name,v4;3=address,v6;2=name,v4",
       1},
      {"*=name,v4;*=address,v6;2=name,v4", "*=name,v4;3=address,v6;2=name,v4",
       7},
      // An exit with no family, a road that accepts no form.
      {"1=name;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=port80,udp,v6;2=name,v4", "1=name,port80,udp,v6;2=name,v4", 1},
      // A space, anywhere.
      {" 1=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1 =name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1= name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=name, v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=name,v4 ;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=name,v4; 2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=name,v4;2=name,v4 ", "1=name,v4;2=name,v4", 1},
      // An empty entry: a leading, a trailing, a doubled ";".
      {";1=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=name,v4;2=name,v4;", "1=name,v4;2=name,v4", 1},
      {"1=name,v4;;2=name,v4", "1=name,v4;2=name,v4", 1},
      // An empty token.
      {"1=name,,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=name,v4,;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=,name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
  };
  for (const Case& c : cases) {
    // No road, for the id of the entry that is well formed, for the id of the
    // entry that is not, and for an id that has only the browser-wide road.
    for (uint32_t id : {0u, 1u, 2u, 7u, 4294967295u}) {
      EXPECT_TRUE(StealthTestRoadOf(c.mMalformed, id).isNothing())
          << "[" << c.mMalformed << "] id " << id;
    }
    // Control: with the one fault mended, the value gives a road.
    EXPECT_TRUE(StealthTestRoadOf(c.mMended, c.mMendedId).isSome())
        << "[" << c.mMended << "] id " << c.mMendedId;
  }
  // A well-formed browser-wide road beside a malformed entry is not read in
  // part: the context that would have had it gets none, and without the
  // malformed entry it has it.
  EXPECT_TRUE(StealthTestRoadOf("*=name,v4;2=bogus", 9).isNothing());
  EXPECT_TRUE(StealthTestRoadOf("*=name,v4;2=name,v6", 9).isSome());
}

TEST(StealthRoute, AFullRoadSendsTheAddress)
{
  StealthRoad road = StealthTestFullRoad();
  StealthRoad withoutAddress = road;
  withoutAddress.mAddress = false;
  for (StealthRouteProxy proxy : kStealthTestTunnelProxies) {
    StealthRoute route =
        StealthTestRouteOf(proxy, road, StealthRouteDestination::kName);
    EXPECT_TRUE(route.mHoldForLookup);
    EXPECT_FALSE(route.mNameToProxy);
    EXPECT_TRUE(route.mAddressV4);
    EXPECT_TRUE(route.mAddressV6);
    // Control: the same road that refuses addresses sends the name.
    StealthRoute control = StealthTestRouteOf(
        proxy, withoutAddress, StealthRouteDestination::kName);
    EXPECT_TRUE(control.mHoldForLookup);
    EXPECT_TRUE(control.mNameToProxy);
    EXPECT_FALSE(control.mAddressV4);
    EXPECT_FALSE(control.mAddressV6);
  }
}

TEST(StealthRoute, ANamesOnlyRoadSendsTheNameAfterOurLookup)
{
  StealthRoad road = StealthTestNamesRoad();
  StealthRoad withAddress = road;
  withAddress.mAddress = true;
  for (StealthRouteProxy proxy : kStealthTestTunnelProxies) {
    StealthRoute route =
        StealthTestRouteOf(proxy, road, StealthRouteDestination::kName);
    EXPECT_EQ(route.mResolver, StealthRouteResolver::kSessionDoH);
    EXPECT_TRUE(route.mHoldForLookup);
    EXPECT_TRUE(route.mNameToProxy);
    EXPECT_FALSE(route.mAddressV4);
    EXPECT_FALSE(route.mAddressV6);
    EXPECT_TRUE(route.mFamilyV4);
    EXPECT_FALSE(route.mFamilyV6);
    EXPECT_FALSE(route.mUdp);
    // Control: the same road with the address accepted sends the address.
    StealthRoute control = StealthTestRouteOf(
        proxy, withAddress, StealthRouteDestination::kName);
    EXPECT_FALSE(control.mNameToProxy);
    EXPECT_TRUE(control.mAddressV4);
    EXPECT_FALSE(control.mAddressV6);
  }
}

TEST(StealthRoute, TheDoHServerGoesByItsAddressOnlyWhereTheExitHasIPv4)
{
  StealthRoad full = StealthTestFullRoad();
  StealthRoad v6Only = StealthTestFullRoad();
  v6Only.mV4 = false;
  StealthRoad names = StealthTestNamesRoad();
  for (StealthRouteProxy proxy : kStealthTestTunnelProxies) {
    StealthRoute both = StealthTestRouteOf(
        proxy, full, StealthRouteDestination::kTheDoHServer);
    EXPECT_FALSE(both.mNameToProxy);
    EXPECT_FALSE(both.mHoldForLookup);
    // The exit with no IPv4 reaches it by name, though it accepts addresses.
    StealthRoute noV4 = StealthTestRouteOf(
        proxy, v6Only, StealthRouteDestination::kTheDoHServer);
    EXPECT_TRUE(noV4.mNameToProxy);
    EXPECT_FALSE(noV4.mHoldForLookup);
    // A road that refuses addresses reaches it by name, though the exit has
    // IPv4.
    StealthRoute namesOnly = StealthTestRouteOf(
        proxy, names, StealthRouteDestination::kTheDoHServer);
    EXPECT_TRUE(namesOnly.mNameToProxy);
    EXPECT_FALSE(namesOnly.mHoldForLookup);
    // Control: a name on the same road waits for our lookup, the DoH server
    // does not.
    EXPECT_TRUE(
        StealthTestRouteOf(proxy, full, StealthRouteDestination::kName)
            .mHoldForLookup);
  }
}

TEST(StealthRoute, PlainHttpTakesTheAbsoluteFormOnlyWhereTheTunnelToPort80IsRefused)
{
  StealthRoad with80 = StealthTestFullRoad();
  StealthRoad without80 = StealthTestFullRoad();
  without80.mPort80 = false;

  StealthRoute refused = StealthTestRouteOf(
      StealthRouteProxy::kHttp, without80, StealthRouteDestination::kName);
  EXPECT_TRUE(refused.mHttpAbsoluteForm);
  // The absolute form does not take away the wait for our lookup.
  EXPECT_TRUE(refused.mHoldForLookup);
  StealthRoute accepted = StealthTestRouteOf(
      StealthRouteProxy::kHttp, with80, StealthRouteDestination::kName);
  EXPECT_FALSE(accepted.mHttpAbsoluteForm);
  EXPECT_TRUE(accepted.mHoldForLookup);
  // The form does not depend on the destination.
  for (StealthRouteDestination destination : kStealthTestDestinations) {
    EXPECT_TRUE(StealthTestRouteOf(StealthRouteProxy::kHttp, without80,
                                   destination)
                    .mHttpAbsoluteForm);
    EXPECT_FALSE(
        StealthTestRouteOf(StealthRouteProxy::kHttp, with80, destination)
            .mHttpAbsoluteForm);
  }
  // SOCKS has no absolute form, and neither has the direct line.
  for (StealthRouteProxy proxy :
       {StealthRouteProxy::kSocks5, StealthRouteProxy::kSocks4,
        StealthRouteProxy::kNone}) {
    EXPECT_FALSE(
        StealthTestRouteOf(proxy, without80, StealthRouteDestination::kName)
            .mHttpAbsoluteForm);
  }
}

TEST(StealthRoute, TheLineHasUdpWholeOrNone)
{
  StealthRoad withUdp = StealthTestFullRoad();
  StealthRoad withoutUdp = StealthTestFullRoad();
  withoutUdp.mUdp = false;
  const StealthRouteDestination name = StealthRouteDestination::kName;
  EXPECT_TRUE(
      StealthTestRouteOf(StealthRouteProxy::kSocks5, withUdp, name).mUdp);
  EXPECT_FALSE(
      StealthTestRouteOf(StealthRouteProxy::kSocks5, withoutUdp, name).mUdp);
  // A proxy that is not SOCKS5 carries no datagrams, whatever the road says.
  EXPECT_FALSE(
      StealthTestRouteOf(StealthRouteProxy::kHttp, withUdp, name).mUdp);
  EXPECT_FALSE(
      StealthTestRouteOf(StealthRouteProxy::kSocks4, withUdp, name).mUdp);
  // The direct line has it, as the retail, whatever the road says.
  EXPECT_TRUE(
      StealthTestRouteOf(StealthRouteProxy::kNone, withUdp, name).mUdp);
  EXPECT_TRUE(
      StealthTestRouteOf(StealthRouteProxy::kNone, withoutUdp, name).mUdp);
}

TEST(StealthRoute, TheFamiliesAreThoseOfTheExit)
{
  // C1 has IPv4, C2 both, C3 IPv6.
  const StealthRoad c1 = StealthTestRoad(true, true, true, true, false, true);
  const StealthRoad c2 = StealthTestRoad(true, true, true, true, true, true);
  const StealthRoad c3 = StealthTestRoad(true, true, true, false, true, true);
  for (StealthRouteProxy proxy : kStealthTestTunnelProxies) {
    StealthRoute r1 =
        StealthTestRouteOf(proxy, c1, StealthRouteDestination::kName);
    EXPECT_TRUE(r1.mFamilyV4);
    EXPECT_FALSE(r1.mFamilyV6);
    EXPECT_TRUE(r1.mAddressV4);
    EXPECT_FALSE(r1.mAddressV6);
    StealthRoute r2 =
        StealthTestRouteOf(proxy, c2, StealthRouteDestination::kName);
    EXPECT_TRUE(r2.mFamilyV4);
    EXPECT_TRUE(r2.mFamilyV6);
    EXPECT_TRUE(r2.mAddressV4);
    EXPECT_TRUE(r2.mAddressV6);
    StealthRoute r3 =
        StealthTestRouteOf(proxy, c3, StealthRouteDestination::kName);
    EXPECT_FALSE(r3.mFamilyV4);
    EXPECT_TRUE(r3.mFamilyV6);
    EXPECT_FALSE(r3.mAddressV4);
    EXPECT_TRUE(r3.mAddressV6);
    // A road that accepts only names has the families of its exit and no
    // address bit; the control is C1 above, the same exit with addresses.
    StealthRoute names = StealthTestRouteOf(proxy, StealthTestNamesRoad(),
                                            StealthRouteDestination::kName);
    EXPECT_TRUE(names.mFamilyV4);
    EXPECT_FALSE(names.mFamilyV6);
    EXPECT_FALSE(names.mAddressV4);
    EXPECT_FALSE(names.mAddressV6);
  }
}

TEST(StealthRoute, WithoutAProxyTheSystemResolvesAsTheRetail)
{
  StealthRoad v4 = StealthTestRoad(true, true, false, true, false, false);
  StealthRoad v6 = StealthTestRoad(true, true, false, false, true, true);
  for (StealthRouteDestination destination : kStealthTestDestinations) {
    StealthRoute r4 =
        StealthTestRouteOf(StealthRouteProxy::kNone, v4, destination);
    EXPECT_EQ(r4.mResolver, StealthRouteResolver::kSystem);
    EXPECT_FALSE(r4.mHoldForLookup);
    EXPECT_FALSE(r4.mNameToProxy);
    EXPECT_FALSE(r4.mAddressV4);
    EXPECT_FALSE(r4.mAddressV6);
    EXPECT_TRUE(r4.mFamilyV4);
    EXPECT_FALSE(r4.mFamilyV6);
    EXPECT_FALSE(r4.mHttpAbsoluteForm);
    StealthRoute r6 =
        StealthTestRouteOf(StealthRouteProxy::kNone, v6, destination);
    EXPECT_FALSE(r6.mFamilyV4);
    EXPECT_TRUE(r6.mFamilyV6);
    // Control: the same road behind a proxy is resolved by the session.
    EXPECT_EQ(
        StealthTestRouteOf(StealthRouteProxy::kSocks5, v4, destination)
            .mResolver,
        StealthRouteResolver::kSessionDoH);
  }
}

TEST(StealthRoute, AnAddressDestinationGoesAsWritten)
{
  for (const StealthRoad& road :
       {StealthTestFullRoad(), StealthTestNamesRoad()}) {
    for (StealthRouteProxy proxy : kStealthTestTunnelProxies) {
      StealthRoute route =
          StealthTestRouteOf(proxy, road, StealthRouteDestination::kAddress);
      EXPECT_FALSE(route.mHoldForLookup);
      EXPECT_FALSE(route.mNameToProxy);
      // Control: a name on the same road waits for our lookup.
      EXPECT_TRUE(
          StealthTestRouteOf(proxy, road, StealthRouteDestination::kName)
              .mHoldForLookup);
    }
  }
}

TEST(StealthRoute, TheProxyTypeOfMozillaNamesTheKind)
{
  EXPECT_EQ(StealthRouteProxyOf("http"_ns), StealthRouteProxy::kHttp);
  EXPECT_EQ(StealthRouteProxyOf("https"_ns), StealthRouteProxy::kHttp);
  EXPECT_EQ(StealthRouteProxyOf("socks"_ns), StealthRouteProxy::kSocks5);
  EXPECT_EQ(StealthRouteProxyOf("socks4"_ns), StealthRouteProxy::kSocks4);
  EXPECT_EQ(StealthRouteProxyOf("direct"_ns), StealthRouteProxy::kNone);
  EXPECT_EQ(StealthRouteProxyOf(""_ns), StealthRouteProxy::kNone);
  // Exact and case-sensitive, and "socks5" is not a type Mozilla names.
  EXPECT_EQ(StealthRouteProxyOf("HTTP"_ns), StealthRouteProxy::kNone);
  EXPECT_EQ(StealthRouteProxyOf("socks5"_ns), StealthRouteProxy::kNone);
  EXPECT_EQ(StealthRouteProxyOf("Socks"_ns), StealthRouteProxy::kNone);
}
