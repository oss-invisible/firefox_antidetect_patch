/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The one rule of how a destination is reached through a road: the reading of
// the registry of the roads (with the kind of the proxy of each entry) and the
// rule itself. All of it is pure, so the tests are tables: no pref, no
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

// The kind of the proxy is a field of the road: the road with the kind given.
StealthRoute StealthTestRouteOf(StealthRouteProxy aProxy,
                                const StealthRoad& aRoad,
                                StealthRouteDestination aDestination) {
  StealthRoad road = aRoad;
  road.mProxy = aProxy;
  return StealthRouteFor(road, aDestination);
}

mozilla::Maybe<StealthRoad> StealthTestRoadOf(const char* aRoads,
                                              uint32_t aId) {
  return StealthRoadFrom(nsDependentCString(aRoads), aId);
}

// Whether the value is malformed for the id, as StealthRoadFrom tells it apart
// from the empty value and from a value with no entry for the id. The out
// parameter starts true, so a reader that leaves it alone is seen.
bool StealthTestIsMalformed(const char* aRoads, uint32_t aId) {
  bool malformed = true;
  StealthRoadFrom(nsDependentCString(aRoads), aId, nullptr, &malformed);
  return malformed;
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
      {"x=name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"*6=name,v4;2=name,v4", "*=name,v4;2=name,v4", 7},
      {"6.0=name,v4;2=name,v4", "60=name,v4;2=name,v4", 60},
      {"0x6=name,v4;2=name,v4", "6=name,v4;2=name,v4", 6},
      // A key with an inner space.
      {"7 8=name,v4;2=name,v4", "78=name,v4;2=name,v4", 78},
      // A key with leading zeros: "0" itself is an id, "00" and "007" are not.
      {"00=name,v4;2=name,v4", "0=name,v4;2=name,v4", 0},
      {"007=name,v4;2=name,v4", "7=name,v4;2=name,v4", 7},
      // A token that is not a known word.
      {"1=name,v4,bogus;2=name,v4", "1=name,v4,udp;2=name,v4", 1},
      {"1=Name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=Socks5,name,v4;2=name,v4", "1=socks5,name,v4;2=name,v4", 1},
      {"1=socks,name,v4;2=name,v4", "1=socks5,name,v4;2=name,v4", 1},
      {"1=https,name,v4;2=name,v4", "1=http,name,v4;2=name,v4", 1},
      // A token twice.
      {"1=name,name,v4;2=name,v4", "1=name,v4;2=name,v4", 1},
      // A key twice, the browser-wide one too.
      {"1=name,v4;1=address,v6;2=name,v4", "1=name,v4;3=address,v6;2=name,v4",
       1},
      {"*=name,v4;*=address,v6;2=name,v4", "*=name,v4;3=address,v6;2=name,v4",
       7},
      // An exit with no family.
      {"1=name;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=;2=name,v4", "1=name,v4;2=name,v4", 1},
      {"1=socks5,name;2=name,v4", "1=socks5,name,v4;2=name,v4", 1},
      {"1=udp;2=name,v4", "1=udp,v4;2=name,v4", 1},
      // Two kinds of proxy in one entry, the same twice or two different.
      {"1=socks5,socks5,name,v4;2=name,v4", "1=socks5,name,v4;2=name,v4", 1},
      {"1=http,socks5,name,v4;2=name,v4", "1=http,name,v4;2=name,v4", 1},
      {"1=name,socks4,v4,http;2=name,v4", "1=name,socks4,v4;2=name,v4", 1},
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
      EXPECT_TRUE(StealthTestIsMalformed(c.mMalformed, id))
          << "[" << c.mMalformed << "] id " << id;
    }
    // Control: with the one fault mended, the value gives a road.
    EXPECT_TRUE(StealthTestRoadOf(c.mMended, c.mMendedId).isSome())
        << "[" << c.mMended << "] id " << c.mMendedId;
    EXPECT_FALSE(StealthTestIsMalformed(c.mMended, c.mMendedId))
        << "[" << c.mMended << "] id " << c.mMendedId;
  }
  // A well-formed browser-wide road beside a malformed entry is not read in
  // part: the context that would have had it gets none, and without the
  // malformed entry it has it.
  EXPECT_TRUE(StealthTestRoadOf("*=name,v4;2=bogus", 9).isNothing());
  EXPECT_TRUE(StealthTestIsMalformed("*=name,v4;2=bogus", 9));
  EXPECT_TRUE(StealthTestRoadOf("*=name,v4;2=name,v6", 9).isSome());
  EXPECT_FALSE(StealthTestIsMalformed("*=name,v4;2=name,v6", 9));
}

TEST(StealthRoute,
     AMalformedValueIsToldApartFromNoEntryAndFromTheEmptyValue)
{
  // The empty value is no road for any id, and it is not malformed.
  for (uint32_t id : {0u, 1u, 2u, 7u, 4294967295u}) {
    bool malformed = true;
    EXPECT_TRUE(StealthRoadFrom(""_ns, id, nullptr, &malformed).isNothing())
        << "id " << id;
    EXPECT_FALSE(malformed) << "id " << id;
  }
  // A well-formed value with no entry for the id and no "*": Nothing, and not
  // malformed.
  {
    bool malformed = true;
    EXPECT_TRUE(
        StealthRoadFrom("5=name,v4"_ns, 6, nullptr, &malformed).isNothing());
    EXPECT_FALSE(malformed);
  }
  // A malformed value: Nothing for the id that has a well-formed entry beside
  // the fault, and malformed.
  {
    bool malformed = false;
    EXPECT_TRUE(StealthRoadFrom("5=name,v4;6=bogus"_ns, 5, nullptr, &malformed)
                    .isNothing());
    EXPECT_TRUE(malformed);
  }
  // The control: the same value without the fault gives the road of the id.
  {
    bool malformed = true;
    EXPECT_TRUE(
        StealthRoadFrom("5=name,v4"_ns, 5, nullptr, &malformed).isSome());
    EXPECT_FALSE(malformed);
  }
}

TEST(StealthRoute, EachKindTokenGivesItsProxyAndNoTokenGivesTheDirectLine)
{
  struct Case {
    const char* mRoads;
    StealthRouteProxy mProxy;
  };
  const Case cases[] = {
      {"1=http,name,v4", StealthRouteProxy::kHttp},
      {"1=socks4,name,v4", StealthRouteProxy::kSocks4},
      {"1=socks5,name,v4", StealthRouteProxy::kSocks5},
      // The kind can stand anywhere in the entry.
      {"1=name,v4,udp,socks5", StealthRouteProxy::kSocks5},
      {"1=name,http,v4", StealthRouteProxy::kHttp},
      // No kind: the direct line.
      {"1=name,v4", StealthRouteProxy::kNone},
      {"1=v4", StealthRouteProxy::kNone},
  };
  for (const Case& c : cases) {
    mozilla::Maybe<StealthRoad> road = StealthTestRoadOf(c.mRoads, 1);
    ASSERT_TRUE(road.isSome()) << c.mRoads;
    EXPECT_EQ(road->mProxy, c.mProxy) << c.mRoads;
  }
  // The kind is the one of the entry that answers, not of another one.
  const char* roads = "*=http,name,v4;5=v4;6=socks5,address,v6";
  EXPECT_EQ(StealthTestRoadOf(roads, 5)->mProxy, StealthRouteProxy::kNone);
  EXPECT_EQ(StealthTestRoadOf(roads, 6)->mProxy, StealthRouteProxy::kSocks5);
  EXPECT_EQ(StealthTestRoadOf(roads, 7)->mProxy, StealthRouteProxy::kHttp);
}

TEST(StealthRoute, TheFormsOfTheDirectLineAreNeitherAskedNorForbidden)
{
  // No kind of proxy: a family is all an entry needs, and the forms it lists
  // are read as they are.
  mozilla::Maybe<StealthRoad> bare = StealthTestRoadOf("1=v6", 1);
  ASSERT_TRUE(bare.isSome());
  EXPECT_EQ(bare->mProxy, StealthRouteProxy::kNone);
  EXPECT_FALSE(bare->mName);
  EXPECT_FALSE(bare->mAddress);
  EXPECT_TRUE(bare->mV6);
  mozilla::Maybe<StealthRoad> forms =
      StealthTestRoadOf("1=name,address,port80,v4,udp", 1);
  ASSERT_TRUE(forms.isSome());
  EXPECT_EQ(forms->mProxy, StealthRouteProxy::kNone);
  EXPECT_TRUE(forms->mName && forms->mAddress && forms->mPort80);
  EXPECT_TRUE(forms->mUdp);
  // Control: a family is still needed with no kind and with a kind, and with
  // a kind the forms are not asked: the entry with none is the road nothing
  // was measured on (AProxyThatWasNotMeasuredGoesByName).
  EXPECT_TRUE(StealthTestRoadOf("1=name,address", 1).isNothing());
  EXPECT_TRUE(StealthTestRoadOf("1=port80,udp", 1).isNothing());
  EXPECT_TRUE(StealthTestRoadOf("1=v4", 1).isSome());
  EXPECT_TRUE(StealthTestRoadOf("1=socks5,name,address", 1).isNothing());
  EXPECT_TRUE(StealthTestRoadOf("1=socks5,port80,udp", 1).isNothing());
  EXPECT_TRUE(StealthTestRoadOf("1=socks5,v4", 1).isSome());
  EXPECT_TRUE(StealthTestRoadOf("1=socks5,port80,v4", 1).isSome());
  EXPECT_TRUE(StealthTestRoadOf("1=socks5,name,v4", 1).isSome());
  EXPECT_TRUE(StealthTestRoadOf("1=socks5,address,v4", 1).isSome());
}

// The row "a road with a proxy that accepts no form is malformed" of
// AMalformedListGivesNoRoadToAnyContext, turned: the road of a proxy nothing
// was measured on (the core could not measure the exit, every form is
// unmeasured) has a kind and a family and no form token. It is a road, not a
// malformed value. Through HTTP and SOCKS5 it goes by name, as the retail
// sends the name to those proxies (the CONNECT of an HTTP proxy,
// network.proxy.socks5_remote_dns true). SOCKS4 is its own case below
// (AnUnmeasuredSocks4GoesByItsIPv4AddressAsTheRetail).
TEST(StealthRoute, AProxyThatWasNotMeasuredGoesByName)
{
  struct Case {
    const char* mRoads;
    uint32_t mId;
    StealthRouteProxy mProxy;
  };
  const Case cases[] = {
      {"1=socks5,v4;2=name,v4", 1, StealthRouteProxy::kSocks5},
      {"1=http,port80,udp,v6;2=name,v4", 1, StealthRouteProxy::kHttp},
      {"*=socks5,v4,v6;2=name,v4", 7, StealthRouteProxy::kSocks5},
  };
  for (const Case& c : cases) {
    EXPECT_FALSE(StealthTestIsMalformed(c.mRoads, c.mId))
        << "[" << c.mRoads << "] id " << c.mId;
    mozilla::Maybe<StealthRoad> road = StealthTestRoadOf(c.mRoads, c.mId);
    ASSERT_TRUE(road.isSome()) << "[" << c.mRoads << "] id " << c.mId;
    EXPECT_EQ(road->mProxy, c.mProxy);
    EXPECT_FALSE(road->mName);
    EXPECT_FALSE(road->mAddress);
    StealthRoute route =
        StealthRouteFor(*road, StealthRouteDestination::kName);
    EXPECT_EQ(route.mResolver, StealthRouteResolver::kSessionDoH)
        << "[" << c.mRoads << "]";
    EXPECT_TRUE(route.mNameToProxy) << "[" << c.mRoads << "]";
    EXPECT_TRUE(route.mHoldForLookup) << "[" << c.mRoads << "]";
    EXPECT_FALSE(route.mAddressV4);
    EXPECT_FALSE(route.mAddressV6);
  }
  // A family is still needed: the same kind with no family is malformed.
  EXPECT_TRUE(StealthTestIsMalformed("1=socks5;2=name,v4", 1));
}

// A SOCKS4 proxy, measured or not, receives the IPv4 address and never the
// name: the retail resolves itself and sends the address
// (network.proxy.socks_remote_dns is false, StaticPrefList.yaml), so a name
// would be SOCKS4a, which the retail never sends. Nothing waits: the transport
// resolves, as on any SOCKS road that receives addresses. SOCKS4 has no IPv6,
// so an exit with IPv6 alone gives no form of ours at all, and the transport
// goes on as it does today; never a name.
TEST(StealthRoute, AnUnmeasuredSocks4GoesByItsIPv4AddressAsTheRetail)
{
  for (const char* roads :
       {"*=socks4,v4,v6;2=name,v4", "*=socks4,name,v4,v6"}) {
    EXPECT_FALSE(StealthTestIsMalformed(roads, 7)) << roads;
    mozilla::Maybe<StealthRoad> road = StealthTestRoadOf(roads, 7);
    ASSERT_TRUE(road.isSome()) << roads;
    EXPECT_EQ(road->mProxy, StealthRouteProxy::kSocks4);
    EXPECT_FALSE(road->mAddress) << roads;
    StealthRoute name = StealthRouteFor(*road, StealthRouteDestination::kName);
    EXPECT_EQ(name.mResolver, StealthRouteResolver::kSessionDoH) << roads;
    EXPECT_FALSE(name.mNameToProxy) << roads;
    EXPECT_FALSE(name.mHoldForLookup) << roads;
    EXPECT_TRUE(name.mAddressV4) << roads;
    EXPECT_FALSE(name.mAddressV6) << roads;
    // The DoH server goes by the IPv4 literal of its bootstrap, never by name.
    StealthRoute doh =
        StealthRouteFor(*road, StealthRouteDestination::kTheDoHServer);
    EXPECT_FALSE(doh.mNameToProxy) << roads;
    EXPECT_FALSE(doh.mHoldForLookup) << roads;
  }
  // An exit with IPv6 alone: SOCKS4 has no IPv6, and still no name.
  mozilla::Maybe<StealthRoad> v6 = StealthTestRoadOf("1=socks4,address,v6", 1);
  ASSERT_TRUE(v6.isSome());
  for (StealthRouteDestination destination : kStealthTestDestinations) {
    StealthRoute route = StealthRouteFor(*v6, destination);
    EXPECT_FALSE(route.mNameToProxy);
    EXPECT_FALSE(route.mHoldForLookup);
    EXPECT_FALSE(route.mAddressV4);
    EXPECT_FALSE(route.mAddressV6);
  }
  // Control: HTTP and SOCKS5 on the same unmeasured road go by name.
  for (const char* roads : {"*=http,v4,v6", "*=socks5,v4,v6"}) {
    mozilla::Maybe<StealthRoad> road = StealthTestRoadOf(roads, 7);
    ASSERT_TRUE(road.isSome()) << roads;
    StealthRoute name = StealthRouteFor(*road, StealthRouteDestination::kName);
    EXPECT_TRUE(name.mNameToProxy) << roads;
    EXPECT_TRUE(name.mHoldForLookup) << roads;
    EXPECT_FALSE(name.mAddressV4) << roads;
  }
}

TEST(StealthRoute, TheAnswerSaysWhetherItIsTheOwnEntryOfTheContext)
{
  const char* roads = "*=http,name,v4;5=socks5,address,v6";
  bool own = false;
  // The own entry.
  mozilla::Maybe<StealthRoad> mine =
      StealthRoadFrom(nsDependentCString(roads), 5, &own);
  ASSERT_TRUE(mine.isSome());
  EXPECT_TRUE(own);
  EXPECT_EQ(mine->mProxy, StealthRouteProxy::kSocks5);
  // The entry "*" answers another id, and it is not an own entry.
  own = true;
  mozilla::Maybe<StealthRoad> browserWide =
      StealthRoadFrom(nsDependentCString(roads), 6, &own);
  ASSERT_TRUE(browserWide.isSome());
  EXPECT_FALSE(own);
  EXPECT_EQ(browserWide->mProxy, StealthRouteProxy::kHttp);
  // No entry at all: Nothing, not own.
  own = true;
  EXPECT_TRUE(
      StealthRoadFrom(nsDependentCString("5=name,v4"), 6, &own).isNothing());
  EXPECT_FALSE(own);
  // A malformed value: Nothing, not own, even for the id of a good entry.
  own = true;
  EXPECT_TRUE(
      StealthRoadFrom(nsDependentCString("5=name,v4;6=bogus"), 5, &own)
          .isNothing());
  EXPECT_FALSE(own);
  // The id 0 is an id like the others, and "*" is never its own entry.
  own = false;
  ASSERT_TRUE(
      StealthRoadFrom(nsDependentCString("0=name,v4;*=name,v6"), 0, &own)
          .isSome());
  EXPECT_TRUE(own);
  own = true;
  ASSERT_TRUE(
      StealthRoadFrom(nsDependentCString("*=name,v6"), 0, &own).isSome());
  EXPECT_FALSE(own);
}

TEST(StealthRoute, AFullRoadSendsTheAddress)
{
  StealthRoad road = StealthTestFullRoad();
  StealthRoad withoutAddress = road;
  withoutAddress.mAddress = false;
  for (StealthRouteProxy proxy : kStealthTestTunnelProxies) {
    StealthRoute route =
        StealthTestRouteOf(proxy, road, StealthRouteDestination::kName);
    // Only an HTTP proxy waits for our lookup on a road that accepts
    // addresses; SOCKS takes the address from the lookup of the transport.
    EXPECT_EQ(route.mHoldForLookup, proxy == StealthRouteProxy::kHttp);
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
    // Control: a name on a road that refuses addresses waits for our lookup,
    // the DoH server does not.
    EXPECT_TRUE(
        StealthTestRouteOf(proxy, names, StealthRouteDestination::kName)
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
      // Control: a name on the same road waits for our lookup when the proxy
      // is HTTP or the road does not accept addresses.
      EXPECT_EQ(
          StealthTestRouteOf(proxy, road, StealthRouteDestination::kName)
              .mHoldForLookup,
          proxy == StealthRouteProxy::kHttp || !road.mAddress);
    }
  }
}

TEST(StealthRoute, ASocksRoadThatAcceptsAddressesDoesNotWaitForOurLookup)
{
  StealthRoad road = StealthTestFullRoad();
  StealthRoad namesOnly = StealthTestNamesRoad();
  for (StealthRouteProxy socks :
       {StealthRouteProxy::kSocks5, StealthRouteProxy::kSocks4}) {
    // The road accepts addresses: nothing waits, whatever is asked for.
    for (StealthRouteDestination destination : kStealthTestDestinations) {
      EXPECT_FALSE(StealthTestRouteOf(socks, road, destination).mHoldForLookup);
    }
    // Control: the same proxy on a road that refuses addresses receives the
    // name, and a name waits for our lookup; but SOCKS4, which never receives
    // a name (AnUnmeasuredSocks4GoesByItsIPv4AddressAsTheRetail), receives the
    // IPv4 address there too, and nothing waits.
    StealthRoute control =
        StealthTestRouteOf(socks, namesOnly, StealthRouteDestination::kName);
    const bool socks4 = socks == StealthRouteProxy::kSocks4;
    EXPECT_EQ(control.mNameToProxy, !socks4);
    EXPECT_EQ(control.mHoldForLookup, !socks4);
    EXPECT_EQ(control.mAddressV4, socks4);
  }
  // An HTTP proxy waits for a name on both roads.
  EXPECT_TRUE(StealthTestRouteOf(StealthRouteProxy::kHttp, road,
                                 StealthRouteDestination::kName)
                  .mHoldForLookup);
  EXPECT_TRUE(StealthTestRouteOf(StealthRouteProxy::kHttp, namesOnly,
                                 StealthRouteDestination::kName)
                  .mHoldForLookup);
}

TEST(StealthRoute, TheKindOfTheProxyComesFromTheEntryOfTheRoad)
{
  // The same exit and forms, read from entries that differ only in their kind.
  struct Case {
    const char* mRoads;
    bool mAbsoluteForm;
    bool mUdp;
    bool mHold;
  };
  const Case cases[] = {
      {"1=http,address,v4,udp", true, false, true},
      {"1=http,address,port80,v4,udp", false, false, true},
      {"1=socks5,address,v4,udp", false, true, false},
      {"1=socks5,address,v4", false, false, false},
      {"1=socks4,address,v4,udp", false, false, false},
      {"1=socks5,name,v4,udp", false, true, true},
  };
  for (const Case& c : cases) {
    mozilla::Maybe<StealthRoad> road = StealthTestRoadOf(c.mRoads, 1);
    ASSERT_TRUE(road.isSome()) << c.mRoads;
    StealthRoute route =
        StealthRouteFor(*road, StealthRouteDestination::kName);
    EXPECT_EQ(route.mResolver, StealthRouteResolver::kSessionDoH) << c.mRoads;
    EXPECT_EQ(route.mHttpAbsoluteForm, c.mAbsoluteForm) << c.mRoads;
    EXPECT_EQ(route.mUdp, c.mUdp) << c.mRoads;
    EXPECT_EQ(route.mHoldForLookup, c.mHold) << c.mRoads;
  }
  // Control: the entry with no kind is the direct line.
  mozilla::Maybe<StealthRoad> direct =
      StealthTestRoadOf("1=address,v4", 1);
  ASSERT_TRUE(direct.isSome());
  StealthRoute route =
      StealthRouteFor(*direct, StealthRouteDestination::kName);
  EXPECT_EQ(route.mResolver, StealthRouteResolver::kSystem);
  EXPECT_FALSE(route.mHoldForLookup);
  EXPECT_TRUE(route.mUdp);
}
