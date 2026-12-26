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
#include "mozilla/TimeStamp.h"

class nsIWebAuthnService;

namespace mozilla::dom {

// The time the cancel of a request takes. Measured on retail Firefox 159.0 on
// Windows Server 2025 without Windows Hello: abort() and a new request in the
// same task end in UnknownError 5-7 ms later (create() and get()), and a
// request made 50 ms after the abort() opens the dialog.
inline constexpr uint32_t kStealthWebAuthnCancelMs = 6;

// The request the service holds and the cancel of the one before it, without
// their promises. Main thread of the parent.
class StealthWaitingRequests {
 public:
  // A request made at aNow. Returns the time at which it fails, or a null time
  // when it waits for the user.
  TimeStamp Arrive(uint64_t aTransactionId, TimeStamp aNow) {
    const bool cancelling = !mCancelOver.IsNull() && aNow < mCancelOver;
    mHeld = Some(Held{aTransactionId, cancelling});
    return cancelling ? mCancelOver : TimeStamp();
  }

  // Cancel() of the transaction aTransactionId at aNow, or Reset() when it is
  // Nothing(). True if that request was held. Only a waiting request has an
  // operation to cancel: one that is about to fail starts no new cancel.
  bool Cancel(const Maybe<uint64_t>& aTransactionId, TimeStamp aNow) {
    if (mHeld.isNothing() ||
        (aTransactionId.isSome() && *aTransactionId != mHeld->transactionId)) {
      return false;
    }
    if (!mHeld->failing) {
      mCancelOver =
          aNow + TimeDuration::FromMilliseconds(kStealthWebAuthnCancelMs);
    }
    mHeld.reset();
    return true;
  }

  // The request is answered, by a security key or by its own failure when a
  // cancel is over. True if it was still held.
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
  TimeStamp mCancelOver;
};

// The service that answers a page: aPlatform, which is Firefox's choice, or the
// one that holds the request when the declared machine cannot show the dialog.
// aAuthrs is Firefox's authrs service. Off the parent's main thread the answer
// is aPlatform.
nsIWebAuthnService* StealthWebAuthnServiceForSession(
    nsIWebAuthnService* aAuthrs, nsIWebAuthnService* aPlatform);

}  // namespace mozilla::dom

#endif
