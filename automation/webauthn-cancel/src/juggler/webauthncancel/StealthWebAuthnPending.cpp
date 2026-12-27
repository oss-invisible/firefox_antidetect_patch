/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthWebAuthnPending.h"

#include "WebAuthnService.h"
#include "mozilla/dom/BrowsingContext.h"
#include "mozilla/dom/CanonicalBrowsingContext.h"
#include "mozilla/dom/WebAuthnTransactionParent.h"
#include "mozilla/dom/WindowGlobalParent.h"
#include "nsThreadUtils.h"

namespace mozilla::dom {

NS_IMPL_ISUPPORTS(StealthWebAuthnPending, nsIJugglerWebAuthnPending)

// An actor holds a transaction id from the request until it completes, also while it checks related origins (the service has not been
// called yet) and for a conditional request (autofill, kept in the service's list of conditional requests: no prompt, no Cancel button).
// Only the service's modal operation is a request the prompt is shown for, so the id counts only when the service runs it as that one.
uint64_t StealthWebAuthnPending::ModalTransactionOf(
    WebAuthnTransactionParent* aActor) {
  if (aActor->mTransactionId.isNothing() || !aActor->mWebAuthnService) {
    return 0;
  }
  // The actor takes its service from @mozilla.org/webauthn/service;1, whose one class is WebAuthnService (dom/webauthn/components.conf).
  auto* service = static_cast<WebAuthnService*>(aActor->mWebAuthnService.get());
  const uint64_t transactionId = aActor->mTransactionId.ref();
  if (service->mActiveTransaction.isSome() &&
      service->mActiveTransaction.ref().transactionId == transactionId) {
    return transactionId;
  }
  return 0;
}

NS_IMETHODIMP
StealthWebAuthnPending::PendingTransactionId(uint64_t aBrowsingContextId,
                                             uint64_t* aResult) {
  MOZ_ASSERT(NS_IsMainThread());
  *aResult = 0;
  RefPtr<CanonicalBrowsingContext> context =
      CanonicalBrowsingContext::Get(aBrowsingContextId);
  if (!context) {
    return NS_ERROR_INVALID_ARG;
  }
  // The service is given the id of the top browsing context whichever frame asked, so the request is looked for in every frame of the tab.
  uint64_t found = 0;
  context->Top()->PreOrderWalk([&found](BrowsingContext* aContext) {
    if (found) {
      return;
    }
    WindowGlobalParent* window = aContext->Canonical()->GetCurrentWindowGlobal();
    if (!window) {
      return;
    }
    for (const auto& actor : window->ManagedPWebAuthnTransactionParent()) {
      found =
          ModalTransactionOf(static_cast<WebAuthnTransactionParent*>(actor));
      if (found) {
        return;
      }
    }
  });
  *aResult = found;
  return NS_OK;
}

}  // namespace mozilla::dom
