/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The requests of a declared machine that cannot show the Windows Hello dialog
// (StealthWaitingWebAuthnService.h): which one waits for the user, and which
// one fails because the cancel of the one before is not over.

#include "StealthWaitingWebAuthnService.h"

#include "gtest/gtest.h"
#include "mozilla/Atomics.h"
#include "mozilla/Monitor.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "nsCOMPtr.h"
#include "nsIThread.h"
#include "nsIWebAuthnService.h"
#include "nsISupportsImpl.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsThreadUtils.h"
#include "prinrval.h"
#include "prthread.h"

using namespace mozilla;
using namespace mozilla::dom;

namespace {

// authrs as the service of the security keys, held by the test: its cancel()
// and reset() stay in the call until the test lets them go, as authrs' do while
// it joins its USB thread. Called on the main thread it returns at once and
// says so, because holding the main thread there would hang the test instead of
// failing it.
class StealthHeldKeys final : public nsIWebAuthnService {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS

  NS_IMETHOD Cancel(uint64_t) override { return Hold(); }
  NS_IMETHOD Reset() override { return Hold(); }

  NS_IMETHOD GetIsUVPAA(bool*) override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD MakeCredential(uint64_t, uint64_t, nsIWebAuthnRegisterArgs*,
                            nsIWebAuthnRegisterPromise*) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD GetAssertion(uint64_t, uint64_t, nsIWebAuthnSignArgs*,
                          nsIWebAuthnSignPromise*) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD HasPendingConditionalGet(uint64_t, const nsAString&,
                                      uint64_t*) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD GetAutoFillEntries(
      uint64_t, nsIWebAuthnAutoFillEntriesCallback*) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD GetAutoFillEntriesForRpId(
      const nsAString&, const nsTArray<nsTArray<uint8_t>>&,
      nsIWebAuthnAutoFillEntriesCallback*) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD SelectAutoFillEntry(uint64_t, const nsTArray<uint8_t>&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD ResumeConditionalGet(uint64_t) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD PinCallback(uint64_t, const nsACString&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD SetHasAttestationConsent(uint64_t, bool) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD SelectionCallback(uint64_t, uint64_t) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD AddVirtualAuthenticator(const nsACString&, const nsACString&,
                                     bool, bool, bool, bool,
                                     nsACString&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD HasVirtualAuthenticator(const nsACString&, bool*) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD RemoveVirtualAuthenticator(const nsACString&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD AddCredential(const nsACString&, const nsACString&, bool,
                           const nsACString&, const nsACString&,
                           const nsACString&, uint32_t) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD GetCredentials(
      const nsACString&,
      nsTArray<RefPtr<nsICredentialParameters>>&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD RemoveCredential(const nsACString&, const nsACString&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD RemoveAllCredentials(const nsACString&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD SetUserVerified(const nsACString&, bool) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD Listen() override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD RunCommand(const nsACString&) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }
  NS_IMETHOD StartLogging() override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD StopLogging() override { return NS_ERROR_NOT_IMPLEMENTED; }

  // Lets every held call, and every later one, return.
  void Release() {
    MonitorAutoLock lock(mMonitor);
    mReleased = true;
    lock.NotifyAll();
  }

  // The calls that reached this service, those that came back, and whether one
  // ran on the main thread.
  Atomic<uint32_t> mCalls{0};
  Atomic<uint32_t> mReturned{0};
  Atomic<bool> mOnMain{false};

 private:
  ~StealthHeldKeys() = default;

  // An event for the main thread, so that a spin reads the counts again.
  static void WakeMain() {
    NS_DispatchToMainThread(
        NS_NewRunnableFunction("StealthHeldKeys::WakeMain", [] {}));
  }

  nsresult Hold() {
    ++mCalls;
    if (NS_IsMainThread()) {
      mOnMain = true;
    } else {
      WaitForRelease();
    }
    ++mReturned;
    WakeMain();
    return NS_OK;
  }

  void WaitForRelease() {
    MOZ_RELEASE_ASSERT(!NS_IsMainThread());
    WakeMain();
    MonitorAutoLock lock(mMonitor);
    while (!mReleased) {
      lock.Wait();
    }
  }

  Monitor mMonitor{"StealthHeldKeys"};
  bool mReleased MOZ_GUARDED_BY(mMonitor) = false;
};

NS_IMPL_ISUPPORTS(StealthHeldKeys, nsIWebAuthnService)

}  // namespace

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

// The cancel() and the reset() of the keys stay in the call until the test lets
// them go. The main thread of the parent does not wait for them: Cancel() and
// Reset() of the waiting service come back, and an event of the test's runs,
// while the first call is still held. The reset waits its turn behind that
// call, so the keys hear both in the order the requests came in.
TEST(StealthWaitingWebAuthnService, TheMainThreadDoesNotWaitForTheKeys)
{
  const RefPtr<StealthHeldKeys> keys = new StealthHeldKeys();
  nsCOMPtr<nsIWebAuthnService> authrs(keys.get());
  nsCOMPtr<nsIWebAuthnService> platform(keys.get());
  // A declared machine that cannot show the dialog, for the birth alone.
  Preferences::SetInt("zoom.stealth.fpp.hw_seed", 7);
  Preferences::SetBool("zoom.stealth.display.core_owned", true);
  StealthWebAuthnServiceAtBirth(authrs, platform);
  Preferences::ClearUser("zoom.stealth.fpp.hw_seed");
  Preferences::ClearUser("zoom.stealth.display.core_owned");
  ASSERT_NE(platform.get(), static_cast<nsIWebAuthnService*>(keys.get()));

  EXPECT_TRUE(NS_SUCCEEDED(platform->Cancel(1)));
  EXPECT_TRUE(NS_SUCCEEDED(platform->Reset()));
  bool ran = false;
  NS_DispatchToMainThread(NS_NewRunnableFunction(
      "TheMainThreadDoesNotWaitForTheKeys", [&ran] { ran = true; }));
  SpinEventLoopUntil("StealthHeldKeys: a call reached the keys"_ns,
                     [&] { return ran && keys->mCalls > 0; });
  EXPECT_FALSE(bool(keys->mOnMain));
  EXPECT_EQ(uint32_t(keys->mCalls), 1u);
  EXPECT_EQ(uint32_t(keys->mReturned), 0u);

  keys->Release();
  SpinEventLoopUntil("StealthHeldKeys: both calls came back"_ns,
                     [&] { return keys->mReturned == 2; });
  EXPECT_EQ(uint32_t(keys->mCalls), 2u);
  EXPECT_FALSE(bool(keys->mOnMain));
}
