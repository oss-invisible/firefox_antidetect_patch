/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The time a declared machine takes to answer
// isUserVerifyingPlatformAuthenticatorAvailable()
// (StealthWebAuthnCapabilities.h): when a call ends, and what the resolver of
// RequestIsUVPAA does with the answer.

#include <cmath>
#include <functional>

#include "StealthWebAuthnCapabilities.h"

#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/TimeStamp.h"
#include "nsThreadUtils.h"

using namespace mozilla;
using namespace mozilla::dom;

namespace {

struct StealthUvpaaTimes {
  StealthUvpaaTimes(uint32_t aFirstMs, const char* aLaterMs) {
    Preferences::SetUint("zoom.stealth.webauthn.uvpaa_first_ms", aFirstMs);
    Preferences::SetCString("zoom.stealth.webauthn.uvpaa_ms", aLaterMs);
  }
  ~StealthUvpaaTimes() {
    Preferences::ClearUser("zoom.stealth.webauthn.uvpaa_first_ms");
    Preferences::ClearUser("zoom.stealth.webauthn.uvpaa_ms");
  }
};

double StealthUvpaaMs(TimeStamp aFrom, TimeStamp aTo) {
  return (aTo - aFrom).ToMilliseconds();
}

}  // namespace

TEST(StealthWebAuthnCapabilities, TheFirstCallTakesTheFirstTime)
{
  StealthUvpaaClock clock;
  const TimeStamp now = TimeStamp::Now();
  const nsTArray<uint32_t> later{3};
  EXPECT_NEAR(StealthUvpaaMs(now, clock.DueTime(now, 40, later)), 40, 0.1);
}

TEST(StealthWebAuthnCapabilities, ACallMadeWhileTheFirstIsOutEndsWithIt)
{
  StealthUvpaaClock clock;
  const TimeStamp start = TimeStamp::Now();
  const nsTArray<uint32_t> later{3};
  const TimeStamp first = clock.DueTime(start, 40, later);
  const TimeStamp soon = start + TimeDuration::FromMilliseconds(1);
  EXPECT_EQ(clock.DueTime(soon, 40, later), first);
  // Near the end of the first one, its own time ends after it.
  const TimeStamp late = start + TimeDuration::FromMilliseconds(39);
  EXPECT_NEAR(StealthUvpaaMs(late, clock.DueTime(late, 40, later)), 3, 0.1);
}

TEST(StealthWebAuthnCapabilities, EveryCallAfterTheFirstTakesATimeOfTheList)
{
  StealthUvpaaClock clock;
  const nsTArray<uint32_t> later{3, 9, 27};
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later);
  const TimeStamp after = start + TimeDuration::FromMilliseconds(100);
  for (int i = 0; i < 64; ++i) {
    const auto ms = static_cast<uint32_t>(
        std::llround(StealthUvpaaMs(after, clock.DueTime(after, 40, later))));
    EXPECT_TRUE(later.Contains(ms)) << ms;
  }
}

TEST(StealthWebAuthnCapabilities, TheCallsAfterTheFirstDoNotFollowTheList)
{
  StealthUvpaaClock clock;
  nsTArray<uint32_t> later;
  for (uint32_t i = 1; i <= 16; ++i) {
    later.AppendElement(i);
  }
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later);
  const TimeStamp after = start + TimeDuration::FromMilliseconds(100);
  nsTArray<uint32_t> times;
  for (int i = 0; i < 64; ++i) {
    times.AppendElement(static_cast<uint32_t>(
        std::llround(StealthUvpaaMs(after, clock.DueTime(after, 40, later)))));
  }
  // A list taken in turn gives the same time every 16 calls; 48 chance matches
  // in a row do not happen.
  bool repeats = true;
  for (size_t i = 0; i + 16 < times.Length(); ++i) {
    repeats = repeats && times[i] == times[i + 16];
  }
  EXPECT_FALSE(repeats);
}

TEST(StealthWebAuthnCapabilities, ACallAfterTheFirstWithNoListIsNotDelayed)
{
  StealthUvpaaClock clock;
  const nsTArray<uint32_t> later;
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later);
  const TimeStamp after = start + TimeDuration::FromMilliseconds(100);
  EXPECT_EQ(clock.DueTime(after, 40, later), after);
}

TEST(StealthWebAuthnCapabilities, AListIsWholeMillisecondsSeparatedByCommas)
{
  EXPECT_TRUE(StealthParseUvpaaTimes("1,2,16,3"_ns) ==
              (nsTArray<uint32_t>{1, 2, 16, 3}));
  EXPECT_TRUE(StealthParseUvpaaTimes("0"_ns) == (nsTArray<uint32_t>{0}));
  for (const char* text :
       {"", ",", "1,", ",1", "1,,2", "1, 2", "a", "-1", "1.5", "60001",
        "99999999999"}) {
    EXPECT_TRUE(StealthParseUvpaaTimes(nsDependentCString(text)).IsEmpty())
        << text;
  }
}

TEST(StealthWebAuthnCapabilities, WithNoDeclaredTimeTheAnswerIsNotDelayed)
{
  {
    StealthUvpaaTimes declared(0, "not a list");
    EXPECT_TRUE(StealthDeclaredUvpaaDue().IsNull());
  }
  StealthUvpaaTimes declared(0, "");
  EXPECT_TRUE(StealthDeclaredUvpaaDue().IsNull());
  int answers = 0;
  std::function<void(const bool&)> resolver = [&answers](const bool& aValue) {
    answers += aValue ? 1 : 100;
  };
  resolver = StealthDeclaredUvpaaTime(std::move(resolver));
  resolver(true);
  EXPECT_EQ(answers, 1);
}

TEST(StealthWebAuthnCapabilities, WithADeclaredTimeTheSameAnswerComesLater)
{
  StealthUvpaaTimes declared(20, "20");
  bool done = false;
  bool value = false;
  const TimeStamp start = TimeStamp::Now();
  TimeStamp end;
  std::function<void(const bool&)> resolver = [&](const bool& aValue) {
    value = aValue;
    end = TimeStamp::Now();
    done = true;
  };
  resolver = StealthDeclaredUvpaaTime(std::move(resolver));
  resolver(true);
  EXPECT_FALSE(done);
  SpinEventLoopUntil("StealthWebAuthnCapabilities: the answer came"_ns,
                     [&] { return done; });
  EXPECT_TRUE(value);
  // A timer may fire a fraction of a millisecond early.
  EXPECT_GE(StealthUvpaaMs(start, end), 19);
}
