/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthContainerTimezone.h"

#include "MainThreadUtils.h"
#include "RuntimeService.h"
#include "mozilla/Assertions.h"
#include "mozilla/Mutex.h"
#include "mozilla/Preferences.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/dom/WorkerPrivate.h"
#include "mozilla/intl/StealthSessionPrefs.h"
#include "nsString.h"
#include "nsTArray.h"

namespace mozilla::dom::workerinternals {

// RuntimeService's friend (RuntimeService.h): the one door to the workers it
// holds and to the mutex that guards them.
class StealthContainerTimezone {
 public:
  // The service workers of the containers in aChanged take the zone of their
  // container in aMap, or the session's when it has none.
  static void UpdateServiceWorkers(RuntimeService& aService,
                                   const nsACString& aMap,
                                   const nsTArray<uint32_t>& aChanged) {
    AssertIsOnMainThread();
    AutoTArray<WorkerPrivate*, 100> workers;
    {
      MutexAutoLock lock(aService.mMutex);
      aService.AddAllTopLevelWorkersToArray(workers);
    }
    for (WorkerPrivate* worker : workers) {
      if (!worker->IsServiceWorker()) {
        continue;
      }
      const uint32_t userContextId =
          worker->GetOriginAttributes().mUserContextId;
      if (!aChanged.Contains(userContextId)) {
        continue;
      }
      nsAutoString zone;
      if (!intl::ContainerTimezone(aMap, userContextId, zone)) {
        intl::OrSessionTimezone(zone);
      }
      worker->UpdateTimezoneOverride(zone);
    }
  }
};

// The map the callback saw last. Null until the call that registers it.
static StaticAutoPtr<nsCString> sStealthContainerZonesSeen;
static bool sStealthContainerZonesRegistered = false;

static void StealthContainerTimezonesChanged(const char* /* aPrefName */,
                                      void* /* aClosure */) {
  AssertIsOnMainThread();
  // The pref itself, not its static mirror: the mirror is updated by a
  // callback of its own, and this one must not depend on which runs first.
  nsAutoCString now;
  (void)Preferences::GetCString("stealthfox.timezone.containers", now);
  if (!sStealthContainerZonesSeen) {
    // The call that registers: nothing changed, and no worker needs it.
    sStealthContainerZonesSeen = new nsCString(now);
    return;
  }
  nsTArray<uint32_t> changed;
  intl::ContainerTimezoneChanges(*sStealthContainerZonesSeen, now, changed);
  *sStealthContainerZonesSeen = now;
  if (changed.IsEmpty()) {
    return;
  }
  if (RuntimeService* runtime = RuntimeService::GetService()) {
    StealthContainerTimezone::UpdateServiceWorkers(*runtime, now, changed);
  }
}

void StealthRegisterContainerTimezone() {
  AssertIsOnMainThread();
  if (sStealthContainerZonesRegistered) {
    return;
  }
  sStealthContainerZonesRegistered = true;
  (void)Preferences::RegisterCallbackAndCall(
      StealthContainerTimezonesChanged, "stealthfox.timezone.containers");
}

void StealthUnregisterContainerTimezone() {
  AssertIsOnMainThread();
  if (!sStealthContainerZonesRegistered) {
    return;
  }
  sStealthContainerZonesRegistered = false;
  (void)Preferences::UnregisterCallback(StealthContainerTimezonesChanged,
                                        "stealthfox.timezone.containers");
  sStealthContainerZonesSeen = nullptr;
}

}  // namespace mozilla::dom::workerinternals
