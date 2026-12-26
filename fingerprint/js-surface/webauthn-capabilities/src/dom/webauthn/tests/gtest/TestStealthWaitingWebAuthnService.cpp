/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The requests of a declared machine that cannot show the Windows Hello dialog
// (StealthWaitingWebAuthnService.h): which one waits for the user, and which
// one fails because the cancel of the one before is not over.

#include "StealthWaitingWebAuthnService.h"

#include "gtest/gtest.h"

using namespace mozilla;
using namespace mozilla::dom;

namespace {

TimeDuration StealthWholeCancel() {
  return TimeDuration::FromMilliseconds(kStealthWebAuthnCancelMs);
}

TimeStamp StealthAfter(TimeStamp aFrom, double aMs) {
  return aFrom + TimeDuration::FromMilliseconds(aMs);
}

}  // namespace

TEST(StealthWaitingWebAuthnService, ARequestWaits)
{
  StealthWaitingRequests requests;
  EXPECT_TRUE(requests.Arrive(1, TimeStamp::Now()).IsNull());
}

TEST(StealthWaitingWebAuthnService, ARequestInsideTheCancelFailsWhenItIsOver)
{
  StealthWaitingRequests requests;
  const TimeStamp cancelled = TimeStamp::Now();
  requests.Arrive(1, cancelled);
  EXPECT_TRUE(requests.Cancel(Some(uint64_t(1)), cancelled));
  const TimeStamp failsAt = requests.Arrive(2, StealthAfter(cancelled, 1));
  ASSERT_FALSE(failsAt.IsNull());
  EXPECT_EQ(failsAt, cancelled + StealthWholeCancel());
  EXPECT_TRUE(requests.Answer(2));
}

TEST(StealthWaitingWebAuthnService, ARequestMadeWhenTheCancelIsOverWaits)
{
  StealthWaitingRequests requests;
  const TimeStamp cancelled = TimeStamp::Now();
  requests.Arrive(1, cancelled);
  requests.Cancel(Some(uint64_t(1)), cancelled);
  EXPECT_TRUE(requests.Arrive(2, cancelled + StealthWholeCancel()).IsNull());
  requests.Cancel(Some(uint64_t(2)), StealthAfter(cancelled, 100));
  EXPECT_TRUE(requests.Arrive(3, StealthAfter(cancelled, 150)).IsNull());
}

// A third request made at once, after one that is about to fail, fails with it:
// the cancel is the one still running, not a new one.
TEST(StealthWaitingWebAuthnService, TwoCancelsInARowRunOneCancel)
{
  StealthWaitingRequests requests;
  const TimeStamp cancelled = TimeStamp::Now();
  requests.Arrive(1, cancelled);
  requests.Cancel(Nothing(), cancelled);
  EXPECT_FALSE(requests.Arrive(2, StealthAfter(cancelled, 1)).IsNull());
  EXPECT_TRUE(requests.Cancel(Nothing(), StealthAfter(cancelled, 2)));
  EXPECT_EQ(requests.Arrive(3, StealthAfter(cancelled, 3)),
            cancelled + StealthWholeCancel());
}

TEST(StealthWaitingWebAuthnService, AWaitingRequestStartsItsOwnCancel)
{
  StealthWaitingRequests requests;
  const TimeStamp first = TimeStamp::Now();
  requests.Arrive(1, first);
  requests.Cancel(Nothing(), first);
  const TimeStamp second = StealthAfter(first, 20);
  EXPECT_TRUE(requests.Arrive(2, second).IsNull());
  requests.Cancel(Some(uint64_t(2)), second);
  EXPECT_EQ(requests.Arrive(3, StealthAfter(second, 1)),
            second + StealthWholeCancel());
}

// The page closes while its request is about to fail: nothing is left to fail.
TEST(StealthWaitingWebAuthnService, ACancelledRequestDoesNotFailLater)
{
  StealthWaitingRequests requests;
  const TimeStamp cancelled = TimeStamp::Now();
  requests.Arrive(1, cancelled);
  requests.Cancel(Some(uint64_t(1)), cancelled);
  requests.Arrive(2, StealthAfter(cancelled, 1));
  EXPECT_TRUE(requests.Cancel(Some(uint64_t(2)), StealthAfter(cancelled, 2)));
  EXPECT_FALSE(requests.Answer(2));
}

TEST(StealthWaitingWebAuthnService, TheCancelOfAnotherRequestLeavesTheHeldOne)
{
  StealthWaitingRequests requests;
  const TimeStamp now = TimeStamp::Now();
  requests.Arrive(1, now);
  EXPECT_FALSE(requests.Cancel(Some(uint64_t(9)), now));
  EXPECT_TRUE(requests.Answer(1));
}

// A security key answered: there is nothing to cancel any more.
TEST(StealthWaitingWebAuthnService, AnAnsweredRequestIsNotCancelled)
{
  StealthWaitingRequests requests;
  const TimeStamp now = TimeStamp::Now();
  requests.Arrive(1, now);
  EXPECT_TRUE(requests.Answer(1));
  EXPECT_FALSE(requests.Cancel(Some(uint64_t(1)), now));
  EXPECT_TRUE(requests.Arrive(2, now).IsNull());
}
