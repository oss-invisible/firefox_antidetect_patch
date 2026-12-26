/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The clock of the times a declared machine takes (StealthDeclaredTimes.h): the
// first call, the calls after it, a connection that was closed for being idle,
// and the list as the pref holds it.

#include <cmath>

#include "StealthDeclaredTimes.h"

#include "gtest/gtest.h"
#include "mozilla/TimeStamp.h"

using namespace mozilla;

namespace {

double StealthTimesMs(TimeStamp aFrom, TimeStamp aTo) {
  return (aTo - aFrom).ToMilliseconds();
}

}  // namespace

TEST(StealthDeclaredTimes, TheFirstCallTakesTheFirstTime)
{
  StealthDeclaredTimesClock clock;
  const TimeStamp now = TimeStamp::Now();
  const nsTArray<uint32_t> later{3};
  EXPECT_NEAR(StealthTimesMs(now, clock.DueTime(now, 40, later)), 40, 0.1);
}

TEST(StealthDeclaredTimes, ACallMadeWhileTheFirstIsOutEndsWithIt)
{
  StealthDeclaredTimesClock clock;
  const TimeStamp start = TimeStamp::Now();
  const nsTArray<uint32_t> later{3};
  const TimeStamp first = clock.DueTime(start, 40, later);
  const TimeStamp soon = start + TimeDuration::FromMilliseconds(1);
  EXPECT_EQ(clock.DueTime(soon, 40, later), first);
  // Near the end of the first one, its own time ends after it.
  const TimeStamp late = start + TimeDuration::FromMilliseconds(39);
  EXPECT_NEAR(StealthTimesMs(late, clock.DueTime(late, 40, later)), 3, 0.1);
}

TEST(StealthDeclaredTimes, EveryCallAfterTheFirstTakesATimeOfTheList)
{
  StealthDeclaredTimesClock clock;
  const nsTArray<uint32_t> later{3, 9, 27};
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later);
  const TimeStamp after = start + TimeDuration::FromMilliseconds(100);
  for (int i = 0; i < 64; ++i) {
    const auto ms = static_cast<uint32_t>(
        std::llround(StealthTimesMs(after, clock.DueTime(after, 40, later))));
    EXPECT_TRUE(later.Contains(ms)) << ms;
  }
}

TEST(StealthDeclaredTimes, TheCallsAfterTheFirstDoNotFollowTheList)
{
  StealthDeclaredTimesClock clock;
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
        std::llround(StealthTimesMs(after, clock.DueTime(after, 40, later)))));
  }
  // A list taken in turn gives the same time every 16 calls; 48 chance matches
  // in a row do not happen.
  bool repeats = true;
  for (size_t i = 0; i + 16 < times.Length(); ++i) {
    repeats = repeats && times[i] == times[i + 16];
  }
  EXPECT_FALSE(repeats);
}

TEST(StealthDeclaredTimes, ACallAfterTheFirstWithNoListIsNotDelayed)
{
  StealthDeclaredTimesClock clock;
  const nsTArray<uint32_t> later;
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later);
  const TimeStamp after = start + TimeDuration::FromMilliseconds(100);
  EXPECT_EQ(clock.DueTime(after, 40, later), after);
}

TEST(StealthDeclaredTimes, AListIsWholeMillisecondsSeparatedByCommas)
{
  EXPECT_TRUE(StealthParseDeclaredTimes("1,2,16,3"_ns) ==
              (nsTArray<uint32_t>{1, 2, 16, 3}));
  EXPECT_TRUE(StealthParseDeclaredTimes("0"_ns) == (nsTArray<uint32_t>{0}));
  for (const char* text :
       {"", ",", "1,", ",1", "1,,2", "1, 2", "a", "-1", "1.5", "60001",
        "99999999999"}) {
    EXPECT_TRUE(StealthParseDeclaredTimes(nsDependentCString(text)).IsEmpty())
        << text;
  }
}

TEST(StealthDeclaredTimes, ACallAfterAnIdleTimeTakesTheFirstTimeAgain)
{
  StealthDeclaredTimesClock clock;
  const nsTArray<uint32_t> later{3};
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later, 1000);
  // Within the idle time of the end of the last call: a time of the list.
  const TimeStamp within = start + TimeDuration::FromMilliseconds(1000);
  EXPECT_NEAR(StealthTimesMs(within, clock.DueTime(within, 40, later, 1000)),
              3, 0.1);
  // Longer than it: the first time again, and the calls after it as before.
  const TimeStamp after = within + TimeDuration::FromMilliseconds(1100);
  EXPECT_NEAR(StealthTimesMs(after, clock.DueTime(after, 40, later, 1000)), 40,
              0.1);
  const TimeStamp next = after + TimeDuration::FromMilliseconds(100);
  EXPECT_NEAR(StealthTimesMs(next, clock.DueTime(next, 40, later, 1000)), 3,
              0.1);
}

TEST(StealthDeclaredTimes, WithNoIdleTimeTheFirstTimeIsPaidOnce)
{
  StealthDeclaredTimesClock clock;
  const nsTArray<uint32_t> later{3};
  const TimeStamp start = TimeStamp::Now();
  clock.DueTime(start, 40, later);
  const TimeStamp muchLater = start + TimeDuration::FromSeconds(3600);
  EXPECT_NEAR(StealthTimesMs(muchLater, clock.DueTime(muchLater, 40, later)), 3,
              0.1);
}
