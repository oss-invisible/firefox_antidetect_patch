/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_StealthJugglerInputGate_h
#define mozilla_StealthJugglerInputGate_h

// Header-only on purpose: it is included by StealthJugglerInput.h alone, so it
// needs no line in dom/base/moz.build.

#include "mozilla/ErrorResult.h"
#include "mozilla/PresShell.h"
#include "mozilla/RefPtr.h"
#include "mozilla/StaticPrefs_dom.h"
#include "mozilla/TimeStamp.h"
#include "mozilla/dom/Document.h"
#include "mozilla/dom/Promise.h"
#include "nsCOMPtr.h"
#include "nsIGlobalObject.h"
#include "nsITimer.h"
#include "nsPresContext.h"
#include "nsRefreshObservers.h"
#include "nsString.h"
#include "nsXULAppAPI.h"

namespace mozilla {

/**
 * Stealthfox [F426]: Firefox turns user input away from a document too young
 * (nsPresContext::UserInputEventsAllowed, asked by
 * PresShell::CanHandleUserInputEvents), and Juggler sends an input only once
 * the process that gets it takes it. This waits for that moment.
 *
 * The answer is Firefox's own, and its two numbers stay in Firefox's prefs.
 * Nothing runs in the page and nothing is turned on to wait: while ticks are
 * missing the refresh driver already ticks for that very reason
 * (nsRefreshDriver::GetReasonsToTick), so the next tick is heard, and when only
 * time is missing one timer of what is left is set. The promise resolves true
 * when the input is taken, false when the document goes away first.
 */
class StealthUserInputWait final {
 public:
  NS_INLINE_DECL_REFCOUNTING(StealthUserInputWait)

  StealthUserInputWait(nsPresContext* aPresContext, dom::Promise* aPromise)
      : mPresContext(aPresContext), mPromise(aPromise) {}

  // Resolves, or sets what brings the wait back here.
  void Step() {
    if (!mPresContext->GetPresShell()) {
      Finish(false);
      return;
    }
    RefPtr<nsPresContext> root = mPresContext->GetRootPresContext();
    if (!root || root->UserInputEventsAllowed()) {
      Finish(true);
      return;
    }
    if (root->NeedsMoreTicksForUserInput()) {
      // The observer stays registered until the ticks are there: one added
      // from inside a tick would be called in that same tick.
      root->RegisterManagedPostRefreshObserver(new ManagedPostRefreshObserver(
          root,
          [self = RefPtr{this}](bool aWasCanceled)
              -> ManagedPostRefreshObserver::Unregister {
            if (aWasCanceled) {
              self->Finish(false);
              return ManagedPostRefreshObserver::Unregister::Yes;
            }
            nsPresContext* now = self->mPresContext->GetRootPresContext();
            if (now && now->NeedsMoreTicksForUserInput()) {
              return ManagedPostRefreshObserver::Unregister::No;
            }
            self->Step();
            return ManagedPostRefreshObserver::Unregister::Yes;
          }));
      return;
    }
    const TimeDuration left =
        TimeDuration::FromMilliseconds(
            StaticPrefs::dom_input_events_security_minTimeElapsedInMS()) -
        (TimeStamp::Now() -
         root->Document()->GetLoadingOrRestoredFromBFCacheTimeStamp());
    auto timer = NS_NewTimerWithCallback(
        [self = RefPtr{this}](nsITimer*) { self->Step(); },
        TimeDuration::Max(left, TimeDuration::FromMilliseconds(1)),
        nsITimer::TYPE_ONE_SHOT, "StealthUserInputWait"_ns);
    if (timer.isErr()) {
      Finish(false);
      return;
    }
    mTimer = timer.unwrap();
  }

 private:
  ~StealthUserInputWait() = default;

  void Finish(bool aTaken) {
    if (RefPtr<dom::Promise> promise = std::move(mPromise)) {
      promise->MaybeResolve(aTaken);
    }
  }

  const RefPtr<nsPresContext> mPresContext;
  RefPtr<dom::Promise> mPromise;
  nsCOMPtr<nsITimer> mTimer;
};

// Leaves *aPromise null when the process of aPresContext takes user input now,
// so that a caller can ask in the task it sends in; else gives it a promise of
// aGlobal of the moment it does.
inline nsresult StealthUserInputOpening(nsPresContext* aPresContext,
                                        nsIGlobalObject* aGlobal,
                                        dom::Promise** aPromise) {
  *aPromise = nullptr;
  // The parent process turns no input away, so nothing is waited for there
  // (PresShell::CanHandleUserInputEvents).
  if (XRE_IsParentProcess()) {
    return NS_OK;
  }
  nsPresContext* root = aPresContext->GetRootPresContext();
  if (!root || root->UserInputEventsAllowed()) {
    return NS_OK;
  }
  ErrorResult error;
  RefPtr<dom::Promise> promise = dom::Promise::Create(aGlobal, error);
  if (error.Failed()) {
    return error.StealNSResult();
  }
  RefPtr<StealthUserInputWait> wait =
      new StealthUserInputWait(aPresContext, promise);
  wait->Step();
  promise.forget(aPromise);
  return NS_OK;
}

}  // namespace mozilla

#endif  // mozilla_StealthJugglerInputGate_h
