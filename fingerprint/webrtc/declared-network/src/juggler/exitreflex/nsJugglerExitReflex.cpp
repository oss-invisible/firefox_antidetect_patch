/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "nsJugglerExitReflex.h"

#include "mozilla/ClearOnShutdown.h"
#include "mozilla/ErrorResult.h"
#include "mozilla/MozPromise.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/dom/Promise.h"
#include "nsThreadUtils.h"
#include "transport/StealthExitStun.h"
#include "xpcpublic.h"

namespace mozilla {

namespace {

StaticRefPtr<nsJugglerExitReflex> sService;

// The promise of the caller, and what settles it: whether an address was observed. The engine's promise is never rejected; the
// rejection is answered like a failed binding, with false.
already_AddRefed<dom::Promise> NewPromise(JSContext* aCx, nsresult* aRv) {
  ErrorResult rv;
  RefPtr<dom::Promise> promise = dom::Promise::Create(xpc::CurrentNativeGlobal(aCx), rv);
  *aRv = rv.StealNSResult();
  return promise.forget();
}

void Settle(const RefPtr<GenericPromise>& aObserved, const RefPtr<dom::Promise>& aPromise) {
  aObserved->Then(
      GetMainThreadSerialEventTarget(), __func__, [aPromise](bool aValue) { aPromise->MaybeResolve(aValue); },
      [aPromise](nsresult) { aPromise->MaybeResolve(false); });
}

}  // namespace

NS_IMPL_ISUPPORTS(nsJugglerExitReflex, nsIJugglerExitReflex)

already_AddRefed<nsIJugglerExitReflex> nsJugglerExitReflex::GetSingleton() {
  if (!sService) {
    sService = new nsJugglerExitReflex();
    ClearOnShutdown(&sService);
  }
  return do_AddRef(sService);
}

NS_IMETHODIMP nsJugglerExitReflex::ObserveLaunchExit(nsIProxyInfo* aProxy, JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  nsresult rv;
  RefPtr<dom::Promise> promise = NewPromise(aCx, &rv);
  NS_ENSURE_SUCCESS(rv, rv);
  Settle(StealthObserveLaunchExit(aProxy), promise);
  promise.forget(aPromise);
  return NS_OK;
}

NS_IMETHODIMP nsJugglerExitReflex::ObserveContextExit(nsIProxyInfo* aProxy, bool aHasIPv6, JSContext* aCx,
                                                      dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  nsresult rv;
  RefPtr<dom::Promise> promise = NewPromise(aCx, &rv);
  NS_ENSURE_SUCCESS(rv, rv);
  Settle(StealthObserveContextExit(aProxy, aHasIPv6), promise);
  promise.forget(aPromise);
  return NS_OK;
}

}  // namespace mozilla
