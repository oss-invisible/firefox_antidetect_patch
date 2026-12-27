/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_dom_StealthWaitingWebAuthnService_h
#define mozilla_dom_StealthWaitingWebAuthnService_h

// WebAuthn on a declared machine that cannot show the Windows Hello dialog: a
// hidden Windows session, and Linux. Retail Firefox on Windows shows the dialog
// and keeps the promise of create() and get() pending until the user answers it
// or the page cancels it, while Firefox's services on these hosts fail in
// milliseconds. The service chosen here holds the request instead. On Linux the
// requests that a security key can answer also go to authrs, Firefox's own
// service for the keys, which keeps them working.
//
// Cancelling a request takes time on Windows: a request made before the cancel
// of the one before is over ends with UnknownError when it is over.

#include <cstdint>

#include "mozilla/Maybe.h"
#include "nsCOMPtr.h"

class nsIWebAuthnService;

namespace mozilla::dom {

// The time the cancel of a request takes. Measured on retail Firefox 159.0 on
// Windows Server 2025 without Windows Hello: abort() and a new request in the
// same task end in UnknownError 5-7 ms later (create() and get()), and a
// request made 50 ms after the abort() opens the dialog.
inline constexpr uint32_t kStealthWebAuthnCancelMs = 6;

// What a Cancel() or a Reset() did to the held request.
enum class StealthCancel {
  NotHeld,  // there is none, or it is the request of another transaction
  Started,  // the request was waiting for the user: its cancel starts
  Dropped,  // the request was to fail: the cancel it fails with goes on
};

// The request the service holds, and whether the cancel of the one before it
// still runs, without their promises. Main thread of the parent. The end of a
// cancel is an event of its own, not a time to compare with: a request read
// before it fails, one read after it waits, however long the main thread took
// in between.
class StealthWaitingRequests {
 public:
  // A request. True when it waits for the user; false when a cancel runs, and
  // the request fails as that cancel ends.
  bool Arrive(uint64_t aTransactionId) {
    mHeld = Some(Held{aTransactionId, mCancelling});
    return !mCancelling;
  }

  // Cancel() of the transaction aTransactionId, or Reset() when it is
  // Nothing(). Only a waiting request has an operation to cancel: one that is
  // about to fail starts no new cancel.
  StealthCancel Cancel(const Maybe<uint64_t>& aTransactionId) {
    if (mHeld.isNothing() ||
        (aTransactionId.isSome() && *aTransactionId != mHeld->transactionId)) {
      return StealthCancel::NotHeld;
    }
    const bool failing = mHeld->failing;
    mHeld.reset();
    if (failing) {
      return StealthCancel::Dropped;
    }
    mCancelling = true;
    return StealthCancel::Started;
  }

  // The cancel that was running is over. True when the held request fails now.
  bool CancelOver() {
    mCancelling = false;
    if (mHeld.isNothing() || !mHeld->failing) {
      return false;
    }
    mHeld.reset();
    return true;
  }

  // A security key answered the request. True if it was still held.
  bool Answer(uint64_t aTransactionId) {
    if (mHeld.isNothing() || mHeld->transactionId != aTransactionId) {
      return false;
    }
    mHeld.reset();
    return true;
  }

 private:
  struct Held {
    uint64_t transactionId;
    bool failing;
  };
  Maybe<Held> mHeld;
  bool mCancelling = false;
};

// The constructor of WebAuthnService ends by handing its two services here:
// aAuthrs, Firefox's service of the security keys, and aPlatform, Firefox's
// choice. When the declared machine cannot show the dialog, both become one
// service that holds the request, with aAuthrs behind it. Otherwise they are
// left as they are.
//
// Runs on any thread, and has to: a page that asks
// isUserVerifyingPlatformAuthenticatorAvailable() first makes the service in a
// task of NS_DispatchBackgroundTask
// (WebAuthnTransactionParent::RecvRequestIsUVPAA). Everything it does is safe
// there. StealthEngineActive() (gfx/thebes/StealthEngineActive.h:38) reads
// zoom.stealth.fpp.hw_seed, a RelaxedAtomicInt32, and
// StealthDisplayIsCoreOwned() (gfx/thebes/StealthCoreOwnedDisplay.h:16, any
// thread) reads zoom.stealth.display.core_owned, a RelaxedAtomicBool. The
// constructor of the service makes a background task queue and nothing else.
// The members of the service that change are touched later only on the parent's
// main thread.
void StealthWebAuthnServiceAtBirth(nsCOMPtr<nsIWebAuthnService>& aAuthrs,
                                   nsCOMPtr<nsIWebAuthnService>& aPlatform);

}  // namespace mozilla::dom

#endif
