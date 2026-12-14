/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// A lookup is answered by DoH or by the host's resolver according to the user
// context it belongs to, with the global mode left at 0. The tables are those
// of the two pure functions: which contexts a value of
// network.trr.stealth.contexts marks as proxied, and which flags a lookup enters
// the host resolver with. The suite is TestStealthSessionResolver, which the
// candidate's gtest filter runs.

#include "../../base/StealthExitFamily.h"
#include "StealthSessionResolver.h"
#include "TRRLoadInfo.h"
#include "TRRService.h"
#include "gtest/gtest.h"
#include "mozilla/Monitor.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/gtest/MozAssertions.h"
#include "mozilla/net/StealthTRRContext.h"
#include "nsCOMPtr.h"
#include "nsHostRecord.h"
#include "nsHostResolver.h"
#include "nsIContentPolicy.h"
#include "nsIDNSService.h"
#include "nsILoadInfo.h"
#include "nsINativeDNSResolverOverride.h"
#include "nsIProtocolProxyService.h"
#include "nsIProxyInfo.h"
#include "nsIRequest.h"
#include "nsNetCID.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsThreadUtils.h"
#include "prnetdb.h"

using namespace mozilla::net;
using mozilla::MonitorAutoLock;
using mozilla::OriginAttributes;
using mozilla::Preferences;

namespace {

nsIDNSService::DNSFlags WithMode(nsIRequest::TRRMode aMode,
                                 nsIDNSService::DNSFlags aOther =
                                     nsIDNSService::RESOLVE_DEFAULT_FLAGS) {
  return static_cast<nsIDNSService::DNSFlags>(
      nsIDNSService::GetFlagsFromTRRMode(aMode) | aOther);
}

// The ids a list marks as proxied, among the ones the test asks about.
const uint32_t kIds[] = {0, 1, 6, 7, 60, 4294967295u};

struct ListCase {
  const char* mList;
  // Which of kIds are proxied, in the order of kIds.
  bool mProxied[sizeof(kIds) / sizeof(kIds[0])];
};

}  // namespace

TEST(TestStealthSessionResolver, ListParsing)
{
  const ListCase cases[] = {
      // Nothing declared: no proxy anywhere.
      {"", {false, false, false, false, false, false}},
      {" ", {false, false, false, false, false, false}},
      // The browser-wide proxy: every context without a proxy of its own.
      {"*", {true, true, true, true, true, true}},
      {" * ", {true, true, true, true, true, true}},
      {"*,6", {true, true, true, true, true, true}},
      {"6,*", {true, true, true, true, true, true}},
      // Contexts with their own proxy: exactly those ids.
      {"6", {false, false, true, false, false, false}},
      {"0", {true, false, false, false, false, false}},
      {"6,7", {false, false, true, true, false, false}},
      {" 6 , 7", {false, false, true, true, false, false}},
      {"\t6,\n7 ", {false, false, true, true, false, false}},
      {",,6,", {false, false, true, false, false, false}},
      {"4294967295", {false, false, false, false, false, true}},
      // Garbage is ignored and does not hide the ids around it.
      {"x,6", {false, false, true, false, false, false}},
      {"6,x,7", {false, false, true, true, false, false}},
      {"x", {false, false, false, false, false, false}},
      {"**", {false, false, false, false, false, false}},
      {"*6", {false, false, false, false, false, false}},
      {"6 7", {false, false, false, false, false, false}},
      {"+6", {false, false, false, false, false, false}},
      {"-6", {false, false, false, false, false, false}},
      {"6.0", {false, false, false, false, false, false}},
      {"0x6", {false, false, false, false, false, false}},
      // Leading zeros are not an id: "06" is neither 6 nor 0.
      {"06", {false, false, false, false, false, false}},
      {"00", {false, false, false, false, false, false}},
      {"007", {false, false, false, false, false, false}},
      // An id must fit 32 bits.
      {"4294967296", {false, false, false, false, false, false}},
      {"99999999999", {false, false, false, false, false, false}},
  };
  for (const ListCase& c : cases) {
    for (size_t i = 0; i < sizeof(kIds) / sizeof(kIds[0]); i++) {
      EXPECT_EQ(StealthContextHasProxy(kIds[i], nsDependentCString(c.mList)),
                c.mProxied[i])
          << "list [" << c.mList << "] context " << kIds[i];
    }
  }
}

TEST(TestStealthSessionResolver, ContextAgainstList)
{
  // The default context has the id 0 and is proxied by "*" or by "0" only.
  EXPECT_TRUE(StealthContextHasProxy(0, "*"_ns));
  EXPECT_TRUE(StealthContextHasProxy(0, "0"_ns));
  EXPECT_FALSE(StealthContextHasProxy(0, "6"_ns));
  EXPECT_FALSE(StealthContextHasProxy(0, ""_ns));
  // A context without a proxy of its own, next to one that has: the list names
  // the second only.
  EXPECT_TRUE(StealthContextHasProxy(6, "6"_ns));
  EXPECT_FALSE(StealthContextHasProxy(7, "6"_ns));
  EXPECT_FALSE(StealthContextHasProxy(0, "6"_ns));
  // With the browser-wide proxy every context is proxied, one with its own
  // proxy included.
  EXPECT_TRUE(StealthContextHasProxy(7, "*,6"_ns));
  EXPECT_TRUE(StealthContextHasProxy(6, "*,6"_ns));
}

TEST(TestStealthSessionResolver, ProxiedLookupIsDoHOnly)
{
  // Whatever mode the caller asked for, a proxied lookup is TRR_ONLY: the mask
  // value, both mode bits set.
  EXPECT_EQ(nsIDNSService::GetFlagsFromTRRMode(nsIRequest::TRR_ONLY_MODE),
            nsIDNSService::RESOLVE_TRR_MODE_MASK);
  for (auto request :
       {nsIRequest::TRR_DEFAULT_MODE, nsIRequest::TRR_DISABLED_MODE,
        nsIRequest::TRR_FIRST_MODE, nsIRequest::TRR_ONLY_MODE}) {
    EXPECT_EQ(StealthResolverFlags(WithMode(request), true, false),
              WithMode(nsIRequest::TRR_ONLY_MODE))
        << "request " << request;
  }
}

TEST(TestStealthSessionResolver, UnproxiedLookupIsNative)
{
  // The services upstream keeps on the host's resolver ask for "TRR disabled"
  // and keep it; a lookup without a mode and one that asks for DoH or for
  // TRR-first become native too, so a context without a proxy never reaches
  // DoH, whatever the other contexts do.
  for (auto request :
       {nsIRequest::TRR_DEFAULT_MODE, nsIRequest::TRR_DISABLED_MODE,
        nsIRequest::TRR_FIRST_MODE, nsIRequest::TRR_ONLY_MODE}) {
    EXPECT_EQ(StealthResolverFlags(WithMode(request), false, false),
              WithMode(nsIRequest::TRR_DISABLED_MODE))
        << "request " << request;
  }
  EXPECT_EQ(WithMode(nsIRequest::TRR_DISABLED_MODE),
            nsIDNSService::RESOLVE_TRR_DISABLED_MODE);
}

TEST(TestStealthSessionResolver, OtherFlagsStay)
{
  // RESOLVE_DISABLE_TRR is another bit: the main-thread synchronous resolve and
  // the retries that skip a TRR-only attempt keep their meaning. So do the
  // cache, priority and address-family bits.
  const nsIDNSService::DNSFlags other = static_cast<nsIDNSService::DNSFlags>(
      nsIDNSService::RESOLVE_DISABLE_TRR | nsIDNSService::RESOLVE_DISABLE_IPV6 |
      nsIDNSService::RESOLVE_BYPASS_CACHE |
      nsIDNSService::RESOLVE_PRIORITY_LOW |
      nsIDNSService::RESOLVE_REFRESH_NEGATIVE_CACHE);
  for (bool proxied : {true, false}) {
    const nsIRequest::TRRMode expected =
        proxied ? nsIRequest::TRR_ONLY_MODE : nsIRequest::TRR_DISABLED_MODE;
    for (auto request :
         {nsIRequest::TRR_DEFAULT_MODE, nsIRequest::TRR_DISABLED_MODE,
          nsIRequest::TRR_FIRST_MODE, nsIRequest::TRR_ONLY_MODE}) {
      EXPECT_EQ(StealthResolverFlags(WithMode(request, other), proxied, false),
                WithMode(expected, other))
          << "proxied " << proxied << " request " << request;
    }
  }
}

TEST(TestStealthSessionResolver, TheResultIsStableUnderASecondCall)
{
  // A lookup and its cancellation both go through the function with the flags
  // the caller gave; applying it to its own result changes nothing.
  const nsIDNSService::DNSFlags other = static_cast<nsIDNSService::DNSFlags>(
      nsIDNSService::RESOLVE_BYPASS_CACHE | nsIDNSService::RESOLVE_SPECULATE);
  for (bool proxied : {true, false}) {
    const nsIDNSService::DNSFlags once =
        StealthResolverFlags(WithMode(nsIRequest::TRR_FIRST_MODE, other),
                             proxied, false);
    EXPECT_EQ(StealthResolverFlags(once, proxied, false), once);
  }
}

TEST(TestStealthSessionResolver, TheDoHServerKeepsItsRequest)
{
  // The DoH request is a request for "TRR disabled" on purpose: resolving the
  // server's own name through DoH would wait for itself. Proxied or not.
  const nsIDNSService::DNSFlags flags =
      WithMode(nsIRequest::TRR_DISABLED_MODE,
               nsIDNSService::RESOLVE_REFRESH_NEGATIVE_CACHE);
  EXPECT_EQ(StealthResolverFlags(flags, true, true), flags);
  EXPECT_EQ(StealthResolverFlags(flags, false, true), flags);
}

// A channel of a context that has a proxy never goes out DIRECT because the lookup of its proxy failed: nsHttpChannel asks
// StealthProxyIsMandatory whether a failed lookup must end the channel. A DoH request always; any other channel when its
// user context is in the declared list; a channel of a context without a proxy keeps upstream's failover.
TEST(TestStealthSessionResolver, ADoHChannelIsAlwaysMandatory)
{
  EXPECT_TRUE(StealthProxyIsMandatory(true, 0, ""_ns));
  EXPECT_TRUE(StealthProxyIsMandatory(true, 6, "7"_ns));
}

TEST(TestStealthSessionResolver, AChannelOfAContextWithAProxyIsMandatory)
{
  EXPECT_TRUE(StealthProxyIsMandatory(false, 6, "6"_ns)) << "a page of a proxied context failed over to DIRECT";
  EXPECT_TRUE(StealthProxyIsMandatory(false, 7, "*,6"_ns));
  EXPECT_TRUE(StealthProxyIsMandatory(false, 0, "*"_ns)) << "the browser-wide proxy covers the default context";
  EXPECT_TRUE(StealthProxyIsMandatory(false, 0, "0, 6"_ns));
}

TEST(TestStealthSessionResolver, AChannelOfAContextWithoutAProxyKeepsUpstream)
{
  EXPECT_FALSE(StealthProxyIsMandatory(false, 7, "6"_ns));
  EXPECT_FALSE(StealthProxyIsMandatory(false, 0, "6"_ns));
  EXPECT_FALSE(StealthProxyIsMandatory(false, 0, ""_ns));
  EXPECT_FALSE(StealthProxyIsMandatory(false, 6, "garbage, 06"_ns));
}

TEST(TestStealthSessionResolver, TheContextAndTheListAreReadFromTheLoadInfoAndThePref)
{
  nsAutoCString old;
  const bool hadValue = NS_SUCCEEDED(Preferences::GetCString("network.trr.stealth.contexts", old));
  RefPtr<TRRLoadInfo> loadInfo = new TRRLoadInfo(nullptr, nsIContentPolicy::TYPE_OTHER);
  OriginAttributes attrs;
  attrs.mUserContextId = 7;
  nsCOMPtr<nsILoadInfo> asLoadInfo = loadInfo.get();
  ASSERT_EQ(asLoadInfo->SetOriginAttributes(attrs), NS_OK);

  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "6,7"_ns), NS_OK);
  EXPECT_TRUE(StealthProxyIsMandatory(false, asLoadInfo));
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "6"_ns), NS_OK);
  EXPECT_FALSE(StealthProxyIsMandatory(false, asLoadInfo));
  EXPECT_TRUE(StealthProxyIsMandatory(true, asLoadInfo)) << "a DoH request does not depend on the list";
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "0"_ns), NS_OK);
  EXPECT_TRUE(StealthProxyIsMandatory(false, nullptr)) << "no load info is the default context";
  EXPECT_FALSE(StealthProxyIsMandatory(false, asLoadInfo));

  if (hadValue) {
    Preferences::SetCString("network.trr.stealth.contexts", old);
  } else {
    Preferences::ClearUser("network.trr.stealth.contexts");
  }
}

// A DoH request exists only because a context has a proxy: an answer of the proxy lookup that leaves it DIRECT (no
// proxy info, or a "direct" one) ends the request instead of connecting it.
static already_AddRefed<nsIProxyInfo> ProxyInfoOfType(const nsACString& aType) {
  nsCOMPtr<nsIProtocolProxyService> pps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
  nsCOMPtr<nsIProxyInfo> info;
  if (!pps || NS_FAILED(pps->NewProxyInfoWithAuth(aType, "192.0.2.7"_ns, 1080, ""_ns, ""_ns, ""_ns, ""_ns, 0, UINT32_MAX,
                                                  nullptr, getter_AddRefs(info)))) {
    return nullptr;
  }
  return info.forget();
}

TEST(TestStealthSessionResolver, AnAnswerWithNoProxyInfoIsRefusedForADoHRequest)
{
  EXPECT_TRUE(StealthTRRProxyAnswerRefused(nullptr));
  EXPECT_EQ(StealthTRRProxyAnswer(NS_OK, nullptr, true), NS_ERROR_PROXY_CONNECTION_REFUSED);
}

TEST(TestStealthSessionResolver, ADirectProxyInfoIsRefusedForADoHRequest)
{
  nsCOMPtr<nsIProxyInfo> direct = ProxyInfoOfType("direct"_ns);
  ASSERT_TRUE(direct);
  EXPECT_TRUE(StealthTRRProxyAnswerRefused(direct));
  EXPECT_EQ(StealthTRRProxyAnswer(NS_OK, direct, true), NS_ERROR_PROXY_CONNECTION_REFUSED);
}

TEST(TestStealthSessionResolver, AProxyAnswerThatIsAProxyIsLeftAlone)
{
  nsCOMPtr<nsIProxyInfo> socks = ProxyInfoOfType("socks"_ns);
  ASSERT_TRUE(socks);
  EXPECT_FALSE(StealthTRRProxyAnswerRefused(socks));
  EXPECT_EQ(StealthTRRProxyAnswer(NS_OK, socks, true), NS_OK);
  nsCOMPtr<nsIProxyInfo> http = ProxyInfoOfType("http"_ns);
  ASSERT_TRUE(http);
  EXPECT_FALSE(StealthTRRProxyAnswerRefused(http));
}

TEST(TestStealthSessionResolver, OnlyADoHRequestIsRefusedAndAFailureKeepsItsStatus)
{
  // A page channel answered DIRECT (a bypass list matched its host) goes DIRECT: the rule is for the DoH request.
  EXPECT_EQ(StealthTRRProxyAnswer(NS_OK, nullptr, false), NS_OK);
  // The status of a failed lookup is the one the fail-closed rule already reads, whatever the answer.
  EXPECT_EQ(StealthTRRProxyAnswer(NS_ERROR_FAILURE, nullptr, true), NS_ERROR_FAILURE);
  EXPECT_EQ(StealthTRRProxyAnswer(NS_BINDING_ABORTED, nullptr, true), NS_BINDING_ABORTED);
  EXPECT_EQ(StealthTRRProxyAnswer(NS_ERROR_ABORT, nullptr, true), NS_ERROR_ABORT);
}

// The hook of nsHostResolver::ResolveHost and DetachCallback: the flags they were given, put through the function of the
// resolver from their address. A context with a proxy is DoH only, a context without one is native. Where the TRR service
// does not exist in the test process the function leaves the flags as they are, and the first check still holds: the hook and
// the function it wraps give the same flags.
TEST(TestStealthSessionResolver, TheHookAppliesTheFlagsThroughTheirAddress)
{
  nsAutoCString old;
  const bool hadValue = NS_SUCCEEDED(Preferences::GetCString("network.trr.stealth.contexts", old));
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "7"_ns), NS_OK);

  const nsIDNSService::DNSFlags given = WithMode(nsIRequest::TRR_DEFAULT_MODE, nsIDNSService::RESOLVE_BYPASS_CACHE);
  OriginAttributes proxied;
  proxied.mUserContextId = 7;
  OriginAttributes plain;
  plain.mUserContextId = 3;

  nsIDNSService::DNSFlags flags = given;
  uint16_t af = PR_AF_UNSPEC;
  StealthApplySessionFlags("a.test"_ns, proxied, nsIDNSService::RESOLVE_TYPE_DEFAULT, &flags, &af);
  EXPECT_EQ(flags, StealthFlagsFollowSession("a.test"_ns, proxied, given));
  nsIDNSService::DNSFlags other = given;
  uint16_t otherAf = PR_AF_UNSPEC;
  StealthApplySessionFlags("a.test"_ns, plain, nsIDNSService::RESOLVE_TYPE_DEFAULT, &other, &otherAf);
  EXPECT_EQ(other, StealthFlagsFollowSession("a.test"_ns, plain, given));
  if (TRRService::Get()) {
    EXPECT_EQ(flags, WithMode(nsIRequest::TRR_ONLY_MODE, nsIDNSService::RESOLVE_BYPASS_CACHE))
        << "a lookup of a context with a proxy is DoH only";
    EXPECT_EQ(other, WithMode(nsIRequest::TRR_DISABLED_MODE, nsIDNSService::RESOLVE_BYPASS_CACHE))
        << "a lookup of a context without a proxy is native";
  } else {
    EXPECT_EQ(flags, given);
    EXPECT_EQ(other, given);
  }

  if (hadValue) {
    Preferences::SetCString("network.trr.stealth.contexts", old);
  } else {
    Preferences::ClearUser("network.trr.stealth.contexts");
  }
}

// The family of a lookup, pure: what GetAFForLookup gives with the pref, with the
// fact of the exit in its place. A standard lookup of any family but IPv4 (no
// family, or the IPv6 one of the AAAA lookup of Happy Eyeballs) is IPv4 when the
// exit has no IPv6; the lookup of another kind of record has no
// family (0) and keeps it; and the negative control, an exit that has IPv6,
// changes nothing.
TEST(TestStealthSessionResolver, TheFamilyOfALookupIsTheExitsWhenItHasNoIPv6)
{
  EXPECT_EQ(StealthLookupFamily(PR_AF_UNSPEC, nsIDNSService::RESOLVE_TYPE_DEFAULT, false), PR_AF_INET);
  EXPECT_EQ(StealthLookupFamily(PR_AF_UNSPEC, nsIDNSService::RESOLVE_TYPE_DEFAULT, true), PR_AF_UNSPEC);
  for (uint16_t type : {nsIDNSService::RESOLVE_TYPE_TXT, nsIDNSService::RESOLVE_TYPE_HTTPSSVC}) {
    EXPECT_EQ(StealthLookupFamily(PR_AF_UNSPEC, type, false), PR_AF_UNSPEC) << "type " << type;
    EXPECT_EQ(StealthLookupFamily(PR_AF_UNSPEC, type, true), PR_AF_UNSPEC) << "type " << type;
  }
  // A family the caller already chose is not widened or narrowed.
  EXPECT_EQ(StealthLookupFamily(PR_AF_INET, nsIDNSService::RESOLVE_TYPE_DEFAULT, true), PR_AF_INET);
  EXPECT_EQ(StealthLookupFamily(PR_AF_INET, nsIDNSService::RESOLVE_TYPE_DEFAULT, false), PR_AF_INET);
  // The AAAA lookup of Happy Eyeballs (af = IPv6) looks up IPv4 when the exit has no IPv6, and stays IPv6 when it has.
  EXPECT_EQ(StealthLookupFamily(PR_AF_INET6, nsIDNSService::RESOLVE_TYPE_DEFAULT, false), PR_AF_INET);
  EXPECT_EQ(StealthLookupFamily(PR_AF_INET6, nsIDNSService::RESOLVE_TYPE_DEFAULT, true), PR_AF_INET6);
  // Another kind of record has no family and keeps whatever it has.
  EXPECT_EQ(StealthLookupFamily(PR_AF_INET6, nsIDNSService::RESOLVE_TYPE_HTTPSSVC, false), PR_AF_INET6);
}

// The hook of nsHostResolver::ResolveHost and DetachCallback gives the family by
// context: the context whose proxy has no IPv6 looks up IPv4 only, the one whose
// proxy has it keeps both, and the two lines of the hook answer the same.
TEST(TestStealthSessionResolver, TheHookGivesTheFamilyOfTheContextsExit)
{
  nsAutoCString oldProxied, oldWithout;
  const bool hadProxied = NS_SUCCEEDED(Preferences::GetCString("network.trr.stealth.contexts", oldProxied));
  const bool hadWithout = NS_SUCCEEDED(Preferences::GetCString("network.trr.stealth.contexts-without-ipv6", oldWithout));
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "6,7"_ns), NS_OK);
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts-without-ipv6", "6"_ns), NS_OK);

  const nsIDNSService::DNSFlags given = nsIDNSService::RESOLVE_DEFAULT_FLAGS;
  auto familyOf = [&](uint32_t aContext, uint16_t aType) {
    OriginAttributes attrs;
    attrs.mUserContextId = aContext;
    nsIDNSService::DNSFlags flags = given;
    uint16_t af = PR_AF_UNSPEC;
    StealthApplySessionFlags("a.test"_ns, attrs, aType, &flags, &af);
    return af;
  };
  // Context 6: a proxy whose exit has no IPv6. Context 7: a proxy that has it.
  EXPECT_EQ(familyOf(6, nsIDNSService::RESOLVE_TYPE_DEFAULT), PR_AF_INET);
  EXPECT_EQ(familyOf(7, nsIDNSService::RESOLVE_TYPE_DEFAULT), PR_AF_UNSPEC);
  // The lookup of an HTTPS record has no family in either.
  EXPECT_EQ(familyOf(6, nsIDNSService::RESOLVE_TYPE_HTTPSSVC), PR_AF_UNSPEC);
  EXPECT_EQ(familyOf(7, nsIDNSService::RESOLVE_TYPE_HTTPSSVC), PR_AF_UNSPEC);
  // A context with no proxy takes the launch's fact.
  EXPECT_EQ(familyOf(3, nsIDNSService::RESOLVE_TYPE_DEFAULT),
            StealthLaunchExitHasIPv6() ? PR_AF_UNSPEC : PR_AF_INET);
  // The AAAA lookup of Happy Eyeballs: IPv4 for the exit without IPv6, IPv6 for the one with.
  auto aaaaFamilyOf = [&](uint32_t aContext) {
    OriginAttributes attrs;
    attrs.mUserContextId = aContext;
    nsIDNSService::DNSFlags flags = given;
    uint16_t af = PR_AF_INET6;
    StealthApplySessionFlags("a.test"_ns, attrs, nsIDNSService::RESOLVE_TYPE_DEFAULT, &flags, &af);
    return af;
  };
  EXPECT_EQ(aaaaFamilyOf(6), PR_AF_INET);
  EXPECT_EQ(aaaaFamilyOf(7), PR_AF_INET6);

  if (hadProxied) {
    Preferences::SetCString("network.trr.stealth.contexts", oldProxied);
  } else {
    Preferences::ClearUser("network.trr.stealth.contexts");
  }
  if (hadWithout) {
    Preferences::SetCString("network.trr.stealth.contexts-without-ipv6", oldWithout);
  } else {
    Preferences::ClearUser("network.trr.stealth.contexts-without-ipv6");
  }
}

namespace {

// A listener of a lookup that keeps every answer it gets. One that holds the thread (aHoldsTheThread) does not return from its
// first answer on a resolver thread until the test lets it: the resolver of the test has one thread, so a lookup queued behind it
// stays queued, whatever the machine does meanwhile (a state the test makes, no wait for a time).
class RecordingResolveCallback final : public nsResolveHostCallback {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS

  explicit RecordingResolveCallback(bool aHoldsTheThread)
      : mMonitor("TestStealthSessionResolver.RecordingResolveCallback"), mHoldsTheThread(aHoldsTheThread) {}

  void OnResolveHostComplete(nsHostResolver* aResolver, nsHostRecord* aRecord, nsresult aStatus, bool aFromStaleCache) override {
    MonitorAutoLock lock(mMonitor);
    mStatuses.AppendElement(aStatus);
    mMonitor.NotifyAll();
    // The main thread of the test spins in WaitForTheFirstAnswer and re-reads the statuses only after an event of its own: this wakes
    // it, after the status is recorded and before this thread may hold itself below. An answer given on the main thread needs none.
    if (!NS_IsMainThread()) {
      NS_DispatchToMainThread(NS_NewRunnableFunction("TestStealthSessionResolver first answer", [] {}));
    }
    // Never on the main thread: an answer given there (a cache hit) must not block the test that would let it go.
    if (mHoldsTheThread && !NS_IsMainThread()) {
      while (!mReleased) {
        lock.Wait();
      }
    }
  }

  bool EqualsAsyncListener(nsIDNSListener* aListener) override { return false; }

  size_t SizeOfIncludingThis(mozilla::MallocSizeOf aMallocSizeOf) const override { return aMallocSizeOf(this); }

  // Spins the main thread's event loop until the first answer has come (the resolver answers every lookup, with an address or an
  // error; OnResolveHostComplete wakes this thread after recording it): the resolver's thread is then inside this callback. False if
  // the loop ended before an answer came.
  bool WaitForTheFirstAnswer() {
    return mozilla::SpinEventLoopUntil("TestStealthSessionResolver::WaitForTheFirstAnswer"_ns, [&]() { return !Statuses().IsEmpty(); });
  }

  void LetTheThreadGo() {
    MonitorAutoLock lock(mMonitor);
    mReleased = true;
    mMonitor.NotifyAll();
  }

  nsTArray<nsresult> Statuses() {
    MonitorAutoLock lock(mMonitor);
    return mStatuses.Clone();
  }

 private:
  ~RecordingResolveCallback() = default;

  mozilla::Monitor mMonitor;
  const bool mHoldsTheThread;
  nsTArray<nsresult> mStatuses MOZ_GUARDED_BY(mMonitor);
  bool mReleased MOZ_GUARDED_BY(mMonitor) = false;
};

NS_IMPL_ISUPPORTS0(RecordingResolveCallback)

// An unsigned pref put back as it was.
class PrefRestorer {
 public:
  explicit PrefRestorer(const char* aName)
      : mName(aName), mHadUserValue(Preferences::HasUserValue(aName)), mOld(Preferences::GetUint(aName)) {}
  ~PrefRestorer() {
    if (mHadUserValue) {
      Preferences::SetUint(mName, mOld);
    } else {
      Preferences::ClearUser(mName);
    }
  }

 private:
  const char* mName;
  const bool mHadUserValue;
  const uint32_t mOld;
};

// A string pref put back as it was.
class CStringPrefRestorer {
 public:
  explicit CStringPrefRestorer(const char* aName) : mName(aName), mHadValue(NS_SUCCEEDED(Preferences::GetCString(aName, mOld))) {}
  ~CStringPrefRestorer() {
    if (mHadValue) {
      Preferences::SetCString(mName, mOld);
    } else {
      Preferences::ClearUser(mName);
    }
  }

 private:
  const char* mName;
  nsAutoCString mOld;
  const bool mHadValue;
};

// The resolver of the test and the listener that holds its only thread. However the test ends, the thread is let go and the resolver
// shut down before the resolver is released: an assertion that fails must not leave a thread inside a callback.
struct ResolverWithItsThreadHeld {
  RefPtr<nsHostResolver> mResolver;
  RefPtr<RecordingResolveCallback> mHeld = new RecordingResolveCallback(true);
  bool mShutDown = false;

  ~ResolverWithItsThreadHeld() { Finish(); }

  void Finish() {
    if (mResolver && !mShutDown) {
      mShutDown = true;
      mHeld->LetTheThreadGo();
      mResolver->Shutdown();
    }
  }
};

bool IsTheCancellationOnly(const nsTArray<nsresult>& aStatuses) { return aStatuses.Length() == 1 && aStatuses[0] == NS_ERROR_ABORT; }

}  // namespace

// The hook of nsHostResolver::DetachCallback (STEALTH-HOOK(network/doh)): a lookup of a context whose exit has no IPv6 is made for
// IPv4 by the hook of ResolveHost, and the cancellation, which nsDNSAsyncRequest::Cancel makes with the flags and the family the lookup
// was asked with (before the hook), must find the record of that lookup, so it computes the same key. The lookup is made pending by
// the state of the resolver, not by a time: the resolver has one thread, and that thread is inside the callback of a first lookup, so
// the second one is queued and cannot be answered until the test lets the first go; the names are answered by the DNS override, so
// nothing leaves the machine. Then the cancellation of the lookup of the context without IPv6 gives its listener exactly one answer,
// the cancellation's own (NS_ERROR_ABORT), before DetachCallback returns, and the record has no callback left that could answer later.
// Without the hook the key of the cancellation has the family the caller gave (the unspecified one), no record has it, the listener
// has no answer from the cancellation, and the answer of the lookup would come later: the first assertion on the statuses of the
// context without IPv6 fails (none where the cancellation's was due). The control, a context whose exit has IPv6, keeps the family the
// caller gave and is found with the hook and without it.
TEST(TestStealthSessionResolver, ACancelledLookupOfAContextWithoutIPv6IsFoundByItsKeyAndAnsweredOnce)
{
  constexpr auto kHeldHost = "held.stealth-detach.example"_ns;
  constexpr auto kHost = "cancelled.stealth-detach.example"_ns;
  constexpr uint32_t kContextWithoutIPv6 = 6;
  constexpr uint32_t kContextWithIPv6 = 7;

  // Two proxied contexts, one of them with an exit that has no IPv6 (the lists the hook of ResolveHost and DetachCallback reads).
  CStringPrefRestorer proxied("network.trr.stealth.contexts");
  CStringPrefRestorer withoutIPv6Pref("network.trr.stealth.contexts-without-ipv6");
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "6,7"_ns), NS_OK);
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts-without-ipv6", "6"_ns), NS_OK);
  // One resolver thread (read when the resolver is made), and the lookups native: with the DoH service in the process a proxied
  // context asks for DoH only, and the mode "off" turns every lookup native in the resolver.
  PrefRestorer anyPriorityThreads("network.dns.max_any_priority_threads");
  PrefRestorer highPriorityThreads("network.dns.max_high_priority_threads");
  PrefRestorer trrMode("network.trr.mode");
  ASSERT_EQ(Preferences::SetUint("network.dns.max_any_priority_threads", 1), NS_OK);
  ASSERT_EQ(Preferences::SetUint("network.dns.max_high_priority_threads", 0), NS_OK);
  ASSERT_EQ(Preferences::SetUint("network.trr.mode", static_cast<uint32_t>(nsIDNSService::MODE_TRROFF)), NS_OK);

  nsCOMPtr<nsINativeDNSResolverOverride> dnsOverride = do_GetService("@mozilla.org/network/native-dns-override;1");
  ASSERT_TRUE(dnsOverride);
  ASSERT_NS_SUCCEEDED(dnsOverride->AddIPOverride(kHeldHost, "127.0.0.1"_ns));
  ASSERT_NS_SUCCEEDED(dnsOverride->AddIPOverride(kHost, "127.0.0.1"_ns));

  ResolverWithItsThreadHeld fixture;
  ASSERT_NS_SUCCEEDED(nsHostResolver::Create(getter_AddRefs(fixture.mResolver)));
  nsHostResolver* resolver = fixture.mResolver;
  RecordingResolveCallback* held = fixture.mHeld;
  RefPtr<RecordingResolveCallback> withoutIPv6 = new RecordingResolveCallback(false);
  RefPtr<RecordingResolveCallback> withIPv6 = new RecordingResolveCallback(false);

  // The arguments of the lookups and of their cancellations: those nsDNSAsyncRequest keeps from the call of its caller.
  const nsIDNSService::DNSFlags flags = nsIDNSService::RESOLVE_TRR_DISABLED_MODE;
  const uint16_t type = nsIDNSService::RESOLVE_TYPE_DEFAULT;
  OriginAttributes firstContext;
  OriginAttributes noIPv6;
  noIPv6.mUserContextId = kContextWithoutIPv6;
  OriginAttributes hasIPv6;
  hasIPv6.mUserContextId = kContextWithIPv6;

  // The first lookup holds the only thread of the resolver inside its callback; the next two are queued behind it.
  ASSERT_NS_SUCCEEDED(resolver->ResolveHost(kHeldHost, ""_ns, -1, type, firstContext, flags, PR_AF_UNSPEC, held));
  ASSERT_TRUE(held->WaitForTheFirstAnswer()) << "the event loop ended before the first lookup was answered (answers seen: "
                                             << held->Statuses().Length() << ")";
  EXPECT_NS_SUCCEEDED(resolver->ResolveHost(kHost, ""_ns, -1, type, noIPv6, flags, PR_AF_UNSPEC, withoutIPv6))
      << "the lookup of the context without IPv6 was not left pending";
  EXPECT_NS_SUCCEEDED(resolver->ResolveHost(kHost, ""_ns, -1, type, hasIPv6, flags, PR_AF_UNSPEC, withIPv6))
      << "the lookup of the context with IPv6 was not left pending";
  EXPECT_TRUE(withoutIPv6->Statuses().IsEmpty()) << "answered before it was cancelled";
  EXPECT_TRUE(withIPv6->Statuses().IsEmpty()) << "answered before it was cancelled";

  // The cancellations, with the arguments of the lookups: each answers its listener before DetachCallback returns.
  resolver->DetachCallback(kHost, ""_ns, type, noIPv6, flags, PR_AF_UNSPEC, withoutIPv6, NS_ERROR_ABORT);
  resolver->DetachCallback(kHost, ""_ns, type, hasIPv6, flags, PR_AF_UNSPEC, withIPv6, NS_ERROR_ABORT);
  EXPECT_TRUE(IsTheCancellationOnly(withoutIPv6->Statuses()))
      << "the cancellation of the lookup of a context without IPv6 did not find its record: its key does not carry the family the "
         "lookup was made for";
  EXPECT_TRUE(IsTheCancellationOnly(withIPv6->Statuses())) << "the cancellation of the lookup of a context with IPv6 did not find its record";

  // The thread goes and the resolver ends what it had queued: a record whose callback was detached answers nobody, so each listener
  // has the one answer of its cancellation and no other.
  fixture.Finish();
  EXPECT_TRUE(IsTheCancellationOnly(withoutIPv6->Statuses())) << "a cancelled lookup answered again";
  EXPECT_TRUE(IsTheCancellationOnly(withIPv6->Statuses())) << "a cancelled lookup answered again";

  dnsOverride->ClearHostOverride(kHeldHost);
  dnsOverride->ClearHostOverride(kHost);
}

// A lookup of a context with a proxy whose DoH request got no answer from the server is tried once more, and a lookup
// the server answered is not. The first status of the lookup (NS_ERROR_UNKNOWN_HOST for NXDOMAIN and for a failed
// channel alike) tells them apart no better than the pair of the skip reason and the status of the channel does, so the
// function reads those two.
namespace {

// The lookup of the session on its first attempt, the way the resolver passes it: the answer of the function for one
// channel status and one skip reason.
bool Retries(nsresult aChannelStatus, TRRSkippedReason aSkipReason) {
  return StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 1,
                                      NS_ERROR_UNKNOWN_HOST, aChannelStatus,
                                      aSkipReason);
}

struct FailureCase {
  const char* mName;
  nsresult mChannelStatus;
  TRRSkippedReason mSkipReason;
};

}  // namespace

// The cases of the map of the failures of the channel: what the proxy or the connection did, the status the channel
// reports and the skip reason TRR::OnStartRequest or TRR::OnStopRequest gave it.
TEST(TestStealthSessionResolver, AFailureOfTheChannelIsRetried)
{
  const FailureCase cases[] = {
      {"CONNECT answered 502", NS_ERROR_PROXY_BAD_GATEWAY,
       TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE},
      {"CONNECT answered 503", NS_ERROR_CONNECTION_REFUSED,
       TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE},
      {"CONNECT answered 504", NS_ERROR_PROXY_GATEWAY_TIMEOUT,
       TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE},
      {"CONNECT answered 403", NS_ERROR_PROXY_FORBIDDEN,
       TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE},
      {"CONNECT answered 400, 404 or 500", NS_ERROR_UNKNOWN_HOST,
       TRRSkippedReason::TRR_CHANNEL_DNS_FAIL},
      {"TCP refused by the proxy", NS_ERROR_PROXY_CONNECTION_REFUSED,
       TRRSkippedReason::TRR_NET_REFUSED},
      {"SOCKS rejected the request", NS_ERROR_CONNECTION_REFUSED,
       TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE},
      {"connection reset before a response", NS_ERROR_NET_RESET,
       TRRSkippedReason::TRR_NET_RESET},
      {"connection dropped inside the tunnel", NS_ERROR_NET_UNCLEAN_SHUTDOWN,
       TRRSkippedReason::TRR_FAILED},
      {"connection closed in the middle of the response",
       NS_ERROR_NET_PARTIAL_TRANSFER, TRRSkippedReason::TRR_FAILED},
      {"a failure the channel does not name", NS_ERROR_FAILURE,
       TRRSkippedReason::TRR_FAILED},
      {"interrupted", NS_ERROR_NET_INTERRUPT,
       TRRSkippedReason::TRR_NET_INTERRUPT},
      {"the name of the proxy does not resolve", NS_ERROR_UNKNOWN_PROXY_HOST,
       TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE},
  };
  for (const FailureCase& c : cases) {
    EXPECT_TRUE(Retries(c.mChannelStatus, c.mSkipReason)) << c.mName;
  }
}

// The channel went well: the server answered, with an answer that says no. None of its answers is asked again.
TEST(TestStealthSessionResolver, AnAnswerOfTheServerIsNotRetried)
{
  const TRRSkippedReason answers[] = {
      TRRSkippedReason::TRR_NXDOMAIN,
      TRRSkippedReason::TRR_NO_ANSWERS,
      TRRSkippedReason::TRR_RCODE_FAIL,
      TRRSkippedReason::TRR_DECODE_FAILED,
      TRRSkippedReason::TRR_SERVER_RESPONSE_ERR,
      // A content type that is not DNS: TRR::FailData names it TRR_FAILED.
      TRRSkippedReason::TRR_FAILED,
  };
  for (TRRSkippedReason reason : answers) {
    EXPECT_FALSE(Retries(NS_OK, reason)) << "skip reason " << static_cast<int>(reason);
  }
}

// An answer of the server is not asked again even when the channel reports a failure beside it.
TEST(TestStealthSessionResolver, AServerAnswerWinsOverAChannelFailureThatComesWithIt)
{
  const TRRSkippedReason answers[] = {
      TRRSkippedReason::TRR_NXDOMAIN,
      TRRSkippedReason::TRR_NO_ANSWERS,
      TRRSkippedReason::TRR_RCODE_FAIL,
      TRRSkippedReason::TRR_DECODE_FAILED,
      TRRSkippedReason::TRR_SERVER_RESPONSE_ERR,
  };
  for (TRRSkippedReason reason : answers) {
    EXPECT_FALSE(Retries(NS_ERROR_NET_RESET, reason)) << "skip reason " << static_cast<int>(reason);
  }
}

// The authentication errors of the proxy are the retry of Mozilla's, which follows the hook.
TEST(TestStealthSessionResolver, TheAuthenticationOfTheProxyIsLeftToMozilla)
{
  EXPECT_FALSE(Retries(NS_ERROR_PROXY_UNAUTHORIZED, TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE));
  EXPECT_FALSE(Retries(NS_ERROR_PROXY_AUTHENTICATION_FAILED, TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE));
}

TEST(TestStealthSessionResolver, ACancellationIsNotRetried)
{
  EXPECT_FALSE(Retries(NS_ERROR_ABORT, TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE));
  EXPECT_FALSE(Retries(NS_BINDING_ABORTED, TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE));
  // The resolver cancels the request: TRR::Cancel records this reason first, whatever status the channel then reports.
  EXPECT_FALSE(Retries(NS_ERROR_NET_RESET, TRRSkippedReason::TRR_REQ_CANCELLED));
  EXPECT_FALSE(Retries(NS_ERROR_ABORT, TRRSkippedReason::TRR_REQ_CANCELLED));
}

TEST(TestStealthSessionResolver, TheTimeoutOfTheRequestIsNotRetried)
{
  EXPECT_FALSE(Retries(NS_ERROR_NET_TIMEOUT_EXTERNAL, TRRSkippedReason::TRR_TIMEOUT));
  EXPECT_FALSE(Retries(NS_ERROR_NET_TIMEOUT_EXTERNAL, TRRSkippedReason::TRR_UNKNOWN_CHANNEL_FAILURE));
  EXPECT_FALSE(Retries(NS_ERROR_NET_RESET, TRRSkippedReason::TRR_TIMEOUT));
}

// One retry, on the first attempt only.
TEST(TestStealthSessionResolver, OnlyTheFirstAttemptIsRetried)
{
  const nsresult status = NS_ERROR_NET_RESET;
  const TRRSkippedReason reason = TRRSkippedReason::TRR_NET_RESET;
  EXPECT_TRUE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 1, NS_ERROR_UNKNOWN_HOST, status, reason));
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 2, NS_ERROR_UNKNOWN_HOST, status, reason)) << "the retry is not retried";
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 3, NS_ERROR_UNKNOWN_HOST, status, reason));
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 0, NS_ERROR_UNKNOWN_HOST, status, reason)) << "no attempt was made";
}

// The lookups that are not the session's are left to Mozilla: the function says no for each of them, with the channel
// failing in the same way as the case that is retried.
TEST(TestStealthSessionResolver, ALookupThatIsNotTheSessionsIsNotTouched)
{
  const nsresult status = NS_ERROR_NET_RESET;
  const TRRSkippedReason reason = TRRSkippedReason::TRR_NET_RESET;
  ASSERT_TRUE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 1, NS_ERROR_UNKNOWN_HOST, status, reason)) << "the control: this one is retried";
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, false, 1, NS_ERROR_UNKNOWN_HOST, status, reason)) << "a context without a proxy";
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, false, true, 1, NS_ERROR_UNKNOWN_HOST, status, reason)) << "a TRR server of its own";
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_FIRST_MODE, true, true, 1, NS_ERROR_UNKNOWN_HOST, status, reason));
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_DEFAULT_MODE, true, true, 1, NS_ERROR_UNKNOWN_HOST, status, reason));
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_DISABLED_MODE, true, true, 1, NS_ERROR_UNKNOWN_HOST, status, reason));
}

// The function the hook calls reads the context from the origin suffix and the list from the pref: the same lookup, with
// the same failed channel, is retried for a context with a proxy and not for one without.
TEST(TestStealthSessionResolver, TheHookReadsTheContextOfTheLookupFromItsSuffixAndThePref)
{
  nsAutoCString old;
  const bool hadValue = NS_SUCCEEDED(Preferences::GetCString("network.trr.stealth.contexts", old));
  const nsresult status = NS_ERROR_NET_RESET;
  const TRRSkippedReason reason = TRRSkippedReason::TRR_NET_RESET;
  const nsCString noServer;

  auto retried = [&](const nsACString& aSuffix, int32_t aAttempts = 1) {
    return StealthSessionRetryTRR(nsIRequest::TRR_ONLY_MODE, noServer, aSuffix, aAttempts, NS_ERROR_UNKNOWN_HOST, reason, status);
  };

  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "6,7"_ns), NS_OK);
  EXPECT_TRUE(retried("^userContextId=6"_ns));
  EXPECT_TRUE(retried("^userContextId=7"_ns));
  EXPECT_FALSE(retried("^userContextId=8"_ns)) << "a context that has no proxy";
  EXPECT_FALSE(retried(""_ns)) << "the default context has no proxy when only 6 and 7 are listed";
  EXPECT_FALSE(retried("^userContextId=6"_ns, 2)) << "the second attempt";

  // The browser-wide proxy: every context, the default one too.
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "*"_ns), NS_OK);
  EXPECT_TRUE(retried(""_ns));
  EXPECT_TRUE(retried("^userContextId=8"_ns));

  // Nothing declared: no proxy anywhere.
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", ""_ns), NS_OK);
  EXPECT_FALSE(retried(""_ns));
  EXPECT_FALSE(retried("^userContextId=6"_ns));

  // The list is read at each call, not once.
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "8"_ns), NS_OK);
  EXPECT_TRUE(retried("^userContextId=8"_ns));
  EXPECT_FALSE(retried("^userContextId=6"_ns));

  // A TRR server of its own is not the session's, in whatever context.
  EXPECT_FALSE(StealthSessionRetryTRR(nsIRequest::TRR_ONLY_MODE, "https://doh.example/dns-query"_ns, "^userContextId=8"_ns, 1, NS_ERROR_UNKNOWN_HOST, reason, status));
  // A server that answered is not asked again, whatever the context.
  EXPECT_FALSE(StealthSessionRetryTRR(nsIRequest::TRR_ONLY_MODE, noServer, "^userContextId=8"_ns, 1, NS_ERROR_UNKNOWN_HOST, TRRSkippedReason::TRR_NXDOMAIN, NS_OK));

  if (hadValue) {
    Preferences::SetCString("network.trr.stealth.contexts", old);
  } else {
    Preferences::ClearUser("network.trr.stealth.contexts");
  }
}

// MaybeRetryTRRLookup is called also for a lookup that succeeded: with A and AAAA the status of the lookup can be OK
// while the channel status and the skip reason are those of the last of the two requests, failed.
TEST(TestStealthSessionResolver, ANameThatResolvedIsNotRetriedWhateverTheChannelOfTheOtherFamily)
{
  const nsresult channel = NS_ERROR_NET_RESET;
  const TRRSkippedReason reason = TRRSkippedReason::TRR_NET_RESET;
  EXPECT_FALSE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 1, NS_OK, channel, reason));
  // The control: the same channel, with the lookup failed, is retried.
  EXPECT_TRUE(StealthSessionShouldRetryTRR(nsIRequest::TRR_ONLY_MODE, true, true, 1, NS_ERROR_UNKNOWN_HOST, channel, reason));

  nsAutoCString old;
  const bool hadValue = NS_SUCCEEDED(Preferences::GetCString("network.trr.stealth.contexts", old));
  ASSERT_EQ(Preferences::SetCString("network.trr.stealth.contexts", "6"_ns), NS_OK);
  const nsCString noServer;
  EXPECT_FALSE(StealthSessionRetryTRR(nsIRequest::TRR_ONLY_MODE, noServer, "^userContextId=6"_ns, 1, NS_OK, reason, channel));
  EXPECT_TRUE(StealthSessionRetryTRR(nsIRequest::TRR_ONLY_MODE, noServer, "^userContextId=6"_ns, 1, NS_ERROR_UNKNOWN_HOST, reason, channel));
  if (hadValue) {
    Preferences::SetCString("network.trr.stealth.contexts", old);
  } else {
    Preferences::ClearUser("network.trr.stealth.contexts");
  }
}
