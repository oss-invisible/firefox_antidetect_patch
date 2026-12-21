/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthServiceWorkerDeclaration.h"

#include "MainThreadUtils.h"
#include "mozilla/Assertions.h"
#include "mozilla/BasePrincipal.h"
#include "mozilla/dom/StealthSessionDeclaration.h"
#include "nsIPrincipal.h"
#include "nsString.h"

namespace mozilla::dom {

void StealthWorkerDeclaration(nsIPrincipal* aPrincipal,
                              RemoteWorkerData& aData) {
  AssertIsOnMainThread();
  MOZ_ASSERT(aPrincipal);

  // The reading of the pages of the worker's context is the one that the
  // requests of the worker with no BrowsingContext make too
  // (GetAgreedContextDeclaration). Same objects the inline code wrote through
  // its two reference parameters.
  GetAgreedContextDeclaration(
      BasePrincipal::Cast(aPrincipal)->OriginAttributesRef(),
      aData.languageOverrideLocale(), aData.timezoneOverride());
}

}  // namespace mozilla::dom
