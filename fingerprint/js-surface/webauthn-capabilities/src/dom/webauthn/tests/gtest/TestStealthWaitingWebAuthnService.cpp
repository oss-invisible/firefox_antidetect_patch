/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The requests of a declared machine that cannot show the Windows Hello dialog
// (StealthWaitingWebAuthnService.h): which one waits for the user, and which
// one fails because the cancel of the one before is not over.

#include "StealthWaitingWebAuthnService.h"

#include "gtest/gtest.h"
#include "nsCOMPtr.h"
#include "nsIThread.h"
#include "nsThreadUtils.h"
#include "prinrval.h"
#include "prthread.h"

using namespace mozilla;
using namespace mozilla::dom;

TEST(StealthWaitingWebAuthnService, ARequestWaits)
{
  StealthWaitingRequests requests;
  EXPECT_TRUE(requests.Arrive(1));
}

// The thread that holds the requests stands still for 100 ms between the cancel
// and the next request. The end of the cancel is still to be read, so the
// request fails with it: what was read first counts, not the time that went by.
// The thread is one of the test's own, so that the main one never sleeps.
TEST(StealthWaitingWebAuthnService, ARequestReadBeforeTheEndOfACancelFails)
{
  nsCOMPtr<nsIThread> thread;
  ASSERT_TRUE(NS_SUCCEEDED(
      NS_NewNamedThread("StealthStill", getter_AddRefs(thread))));
  NS_DispatchAndSpinEventLoopUntilComplete(
      "ARequestReadBeforeTheEndOfACancelFails"_ns, thread,
      NS_NewRunnableFunction("StealthStill", [] {
        MOZ_RELEASE_ASSERT(!NS_IsMainThread());
        StealthWaitingRequests requests;
        requests.Arrive(1);
        EXPECT_EQ(requests.Cancel(Some(uint64_t(1))), StealthCancel::Started);
        PR_Sleep(PR_MillisecondsToInterval(100));
        EXPECT_FALSE(requests.Arrive(2));
        EXPECT_TRUE(requests.CancelOver());
        EXPECT_FALSE(requests.Answer(2));
      }));
  thread->Shutdown();
}

TEST(StealthWaitingWebAuthnService, ARequestReadAfterTheEndOfACancelWaits)
{
  StealthWaitingRequests requests;
  requests.Arrive(1);
  requests.Cancel(Some(uint64_t(1)));
  EXPECT_FALSE(requests.CancelOver());
  EXPECT_TRUE(requests.Arrive(2));
  EXPECT_TRUE(requests.Answer(2));
}

// A third request made at once, after one that is about to fail, fails too:
// the cancel is the one still running, not a new one.
TEST(StealthWaitingWebAuthnService, TwoCancelsInARowRunOneCancel)
{
  StealthWaitingRequests requests;
  requests.Arrive(1);
  requests.Cancel(Nothing());
  EXPECT_FALSE(requests.Arrive(2));
  EXPECT_EQ(requests.Cancel(Nothing()), StealthCancel::Dropped);
  EXPECT_FALSE(requests.Arrive(3));
  EXPECT_TRUE(requests.CancelOver());
}

TEST(StealthWaitingWebAuthnService, AWaitingRequestStartsItsOwnCancel)
{
  StealthWaitingRequests requests;
  requests.Arrive(1);
  requests.Cancel(Nothing());
  requests.CancelOver();
  EXPECT_TRUE(requests.Arrive(2));
  EXPECT_EQ(requests.Cancel(Some(uint64_t(2))), StealthCancel::Started);
  EXPECT_FALSE(requests.Arrive(3));
  EXPECT_TRUE(requests.CancelOver());
  EXPECT_TRUE(requests.Arrive(4));
}

// The page closes while its request is about to fail: nothing is left to fail.
TEST(StealthWaitingWebAuthnService, ACancelledRequestDoesNotFailLater)
{
  StealthWaitingRequests requests;
  requests.Arrive(1);
  requests.Cancel(Some(uint64_t(1)));
  requests.Arrive(2);
  EXPECT_EQ(requests.Cancel(Some(uint64_t(2))), StealthCancel::Dropped);
  EXPECT_FALSE(requests.CancelOver());
}

TEST(StealthWaitingWebAuthnService, TheCancelOfAnotherRequestLeavesTheHeldOne)
{
  StealthWaitingRequests requests;
  requests.Arrive(1);
  EXPECT_EQ(requests.Cancel(Some(uint64_t(9))), StealthCancel::NotHeld);
  EXPECT_TRUE(requests.Answer(1));
}

// A security key answered: there is nothing to cancel any more.
TEST(StealthWaitingWebAuthnService, AnAnsweredRequestIsNotCancelled)
{
  StealthWaitingRequests requests;
  requests.Arrive(1);
  EXPECT_TRUE(requests.Answer(1));
  EXPECT_EQ(requests.Cancel(Some(uint64_t(1))), StealthCancel::NotHeld);
  EXPECT_TRUE(requests.Arrive(2));
}
