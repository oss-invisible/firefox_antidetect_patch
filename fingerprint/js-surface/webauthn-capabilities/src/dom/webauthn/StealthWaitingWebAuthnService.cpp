/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthWaitingWebAuthnService.h"

#include <functional>
#include <utility>

#include "StealthCoreOwnedDisplay.h"
#include "StealthEngineActive.h"
#include "WebAuthnEnumStrings.h"
#include "mozilla/dom/WebAuthnPromiseHolder.h"
#include "nsIWebAuthnResult.h"
#include "nsIWebAuthnService.h"
#include "nsThreadUtils.h"

namespace mozilla::dom {

namespace {

// A security key of the host can answer only on Linux: on Windows every request
// goes to the Windows dialog, which this session does not show.
#ifdef XP_WIN
constexpr bool kStealthSecurityKeysAnswer = false;
#else
constexpr bool kStealthSecurityKeysAnswer = true;
#endif

// The service of a session that cannot show the dialog. It holds one request,
// the modal operation of WebAuthnService, until that service cancels or resets
// it. WebAuthnService keeps the conditional requests itself and asks nothing
// else of this service that would reach a user. It takes the place of both
// services of WebAuthnService, authrs included, so that every call that starts or
// ends a request of a security key goes through the queue below. Born on any
// thread (StealthWebAuthnServiceAtBirth), its requests live on the main thread
// of the parent.
class StealthWaitingWebAuthnService final : public nsIWebAuthnService {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIWEBAUTHNSERVICE

  explicit StealthWaitingWebAuthnService(nsIWebAuthnService* aAuthrs)
      : mAuthrs(aAuthrs) {
    MOZ_ALWAYS_SUCCEEDS(NS_CreateBackgroundTaskQueue(
        "StealthWaitingWebAuthnService", getter_AddRefs(mKeys)));
  }

 private:
  ~StealthWaitingWebAuthnService() = default;

  // Holds the request, which aReject rejects. False when a cancel runs: the
  // request fails as that cancel ends.
  bool Hold(uint64_t aTransactionId, std::function<void(nsresult)>&& aReject) {
    mReject = std::move(aReject);
    return mRequests.Arrive(aTransactionId);
  }

  // Ends the held request of a Cancel() or a Reset() with NotAllowedError. A
  // cancel that starts here ends as an event of its own, armed before authrs
  // hears of the cancel.
  void Drop(StealthCancel aCancel) {
    if (aCancel == StealthCancel::NotHeld) {
      return;
    }
    if (aCancel == StealthCancel::Started) {
      NS_DelayedDispatchToCurrentThread(
          NS_NewRunnableFunction("StealthWaitingWebAuthnService::CancelOver",
                                 [self = RefPtr{this}]() {
                                   if (self->mRequests.CancelOver()) {
                                     self->Reject(NS_ERROR_DOM_UNKNOWN_ERR);
                                   }
                                 }),
          kStealthWebAuthnCancelMs);
    }
    Reject(NS_ERROR_DOM_NOT_ALLOWED_ERR);
  }

  // Runs aCall, a call to authrs, on the queue of the security keys. authrs
  // joins its USB thread in cancel() and reset(), up to 100 ms on Linux, and
  // retail Firefox on Windows waits for nothing there: the calls run off the
  // main thread, in the order the requests come in.
  template <typename Call>
  void OnKeys(const char* aName, Call&& aCall) {
    (void)mKeys->Dispatch(
        NS_NewRunnableFunction(aName, std::forward<Call>(aCall)),
        NS_DISPATCH_EVENT_MAY_BLOCK);
  }

  void Reject(nsresult aError) {
    if (mReject) {
      std::exchange(mReject, nullptr)(aError);
    }
  }

  // A security key answered the request. True if it was still held.
  bool Answered(uint64_t aTransactionId) {
    if (!mRequests.Answer(aTransactionId)) {
      return false;
    }
    mReject = nullptr;
    return true;
  }

  // The promise a security key answers in place of aPage, the promise of the
  // page. A result reaches aPage, and so does the error of a key that holds an
  // excluded credential. Any other error leaves the page waiting.
  template <typename Holder, typename KeyPromise, typename PagePromise>
  already_AddRefed<Holder> ForKey(uint64_t aTransactionId, PagePromise* aPage) {
    RefPtr<Holder> key = new Holder(GetMainThreadSerialEventTarget());
    const RefPtr<KeyPromise> answer = key->Ensure();
    answer->Then(
        GetMainThreadSerialEventTarget(), __func__,
        [self = RefPtr{this}, page = nsCOMPtr<PagePromise>(aPage),
         aTransactionId](
            const typename KeyPromise::ResolveOrRejectValue& aValue) {
          if (aValue.IsResolve()) {
            if (self->Answered(aTransactionId)) {
              page->Resolve(aValue.ResolveValue());
            }
          } else if (aValue.RejectValue() == NS_ERROR_DOM_INVALID_STATE_ERR &&
                     self->Answered(aTransactionId)) {
            page->Reject(NS_ERROR_DOM_INVALID_STATE_ERR);
          }
        });
    return key.forget();
  }

  const nsCOMPtr<nsIWebAuthnService> mAuthrs;
  nsCOMPtr<nsISerialEventTarget> mKeys;
  StealthWaitingRequests mRequests;
  std::function<void(nsresult)> mReject;
};

NS_IMPL_ISUPPORTS(StealthWaitingWebAuthnService, nsIWebAuthnService)

NS_IMETHODIMP
StealthWaitingWebAuthnService::MakeCredential(
    uint64_t aTransactionId, uint64_t aBrowsingContextId,
    nsIWebAuthnRegisterArgs* aArgs, nsIWebAuthnRegisterPromise* aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  const nsCOMPtr<nsIWebAuthnRegisterPromise> promise(aPromise);
  if (!Hold(aTransactionId,
            [promise](nsresult aError) { promise->Reject(aError); }) ||
      !kStealthSecurityKeysAnswer) {
    return NS_OK;
  }
  nsAutoString attachment;
  (void)aArgs->GetAuthenticatorAttachment(attachment);
  if (attachment.EqualsLiteral(
          MOZ_WEBAUTHN_AUTHENTICATOR_ATTACHMENT_PLATFORM)) {
    return NS_OK;  // authrs has no platform authenticator.
  }
  RefPtr<WebAuthnRegisterPromiseHolder> key =
      ForKey<WebAuthnRegisterPromiseHolder, WebAuthnRegisterPromise>(
          aTransactionId, aPromise);
  OnKeys("StealthWaitingWebAuthnService::MakeCredential",
         [authrs = mAuthrs, aTransactionId, aBrowsingContextId,
          args = nsCOMPtr<nsIWebAuthnRegisterArgs>(aArgs), key]() {
           if (NS_FAILED(authrs->MakeCredential(
                   aTransactionId, aBrowsingContextId, args, key))) {
             key->Reject(NS_ERROR_DOM_NOT_ALLOWED_ERR);
           }
         });
  return NS_OK;
}

// STEALTH-MIRROR(waitingwebauthn-getassertion) WebAuthnService::GetAssertion, WebAuthnService.cpp at FIREFOX_162_0_2_RELEASE
// The signature only: it is the nsIWebAuthnService method both classes
// implement, and the body below is ours.
NS_IMETHODIMP
StealthWaitingWebAuthnService::GetAssertion(uint64_t aTransactionId,
                                            uint64_t aBrowsingContextId,
                                            nsIWebAuthnSignArgs* aArgs,
                                            nsIWebAuthnSignPromise* aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  const nsCOMPtr<nsIWebAuthnSignPromise> promise(aPromise);
  if (!Hold(aTransactionId,
            [promise](nsresult aError) { promise->Reject(aError); }) ||
      !kStealthSecurityKeysAnswer) {
    return NS_OK;
  }
  RefPtr<WebAuthnSignPromiseHolder> key =
      ForKey<WebAuthnSignPromiseHolder, WebAuthnSignPromise>(aTransactionId,
                                                             aPromise);
  OnKeys("StealthWaitingWebAuthnService::GetAssertion",
         [authrs = mAuthrs, aTransactionId, aBrowsingContextId,
          args = nsCOMPtr<nsIWebAuthnSignArgs>(aArgs), key]() {
           if (NS_FAILED(authrs->GetAssertion(
                   aTransactionId, aBrowsingContextId, args, key))) {
             key->Reject(NS_ERROR_DOM_NOT_ALLOWED_ERR);
           }
         });
  return NS_OK;
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::Cancel(uint64_t aTransactionId) {
  MOZ_ASSERT(NS_IsMainThread());
  Drop(mRequests.Cancel(Some(aTransactionId)));
  OnKeys("StealthWaitingWebAuthnService::Cancel",
         [authrs = mAuthrs, aTransactionId]() {
           (void)authrs->Cancel(aTransactionId);
         });
  return NS_OK;
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::Reset() {
  MOZ_ASSERT(NS_IsMainThread());
  Drop(mRequests.Cancel(Nothing()));
  OnKeys("StealthWaitingWebAuthnService::Reset",
         [authrs = mAuthrs]() { (void)authrs->Reset(); });
  return NS_OK;
}

// No passkey of the host is offered to a page: the autofill of a declared
// machine is empty.
NS_IMETHODIMP
StealthWaitingWebAuthnService::GetAutoFillEntriesForRpId(
    const nsAString& aRpId, const nsTArray<nsTArray<uint8_t>>& aAllowList,
    nsIWebAuthnAutoFillEntriesCallback* aCallback) {
  aCallback->Resolve(nsTArray<RefPtr<nsIWebAuthnAutoFillEntry>>{});
  return NS_OK;
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::GetIsUVPAA(bool* aAvailable) {
  return mAuthrs->GetIsUVPAA(aAvailable);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::HasPendingConditionalGet(
    uint64_t aBrowsingContextId, const nsAString& aOrigin, uint64_t* aRv) {
  return mAuthrs->HasPendingConditionalGet(aBrowsingContextId, aOrigin, aRv);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::GetAutoFillEntries(
    uint64_t aTransactionId, nsIWebAuthnAutoFillEntriesCallback* aCallback) {
  return mAuthrs->GetAutoFillEntries(aTransactionId, aCallback);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::SelectAutoFillEntry(
    uint64_t aTransactionId, const nsTArray<uint8_t>& aCredentialId) {
  return mAuthrs->SelectAutoFillEntry(aTransactionId, aCredentialId);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::ResumeConditionalGet(uint64_t aTransactionId) {
  return mAuthrs->ResumeConditionalGet(aTransactionId);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::PinCallback(uint64_t aTransactionId,
                                           const nsACString& aPin) {
  return mAuthrs->PinCallback(aTransactionId, aPin);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::SetHasAttestationConsent(uint64_t aTransactionId,
                                                        bool aHasConsent) {
  return mAuthrs->SetHasAttestationConsent(aTransactionId, aHasConsent);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::SelectionCallback(uint64_t aTransactionId,
                                                 uint64_t aIndex) {
  return mAuthrs->SelectionCallback(aTransactionId, aIndex);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::AddVirtualAuthenticator(
    const nsACString& aProtocol, const nsACString& aTransport,
    bool aHasResidentKey, bool aHasUserVerification, bool aIsUserConsenting,
    bool aIsUserVerified, nsACString& aRetval) {
  return mAuthrs->AddVirtualAuthenticator(
      aProtocol, aTransport, aHasResidentKey, aHasUserVerification,
      aIsUserConsenting, aIsUserVerified, aRetval);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::HasVirtualAuthenticator(
    const nsACString& aAuthenticatorId, bool* aRetval) {
  return mAuthrs->HasVirtualAuthenticator(aAuthenticatorId, aRetval);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::RemoveVirtualAuthenticator(
    const nsACString& aAuthenticatorId) {
  return mAuthrs->RemoveVirtualAuthenticator(aAuthenticatorId);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::AddCredential(
    const nsACString& aAuthenticatorId, const nsACString& aCredentialId,
    bool aIsResidentCredential, const nsACString& aRpId,
    const nsACString& aPrivateKey, const nsACString& aUserHandle,
    uint32_t aSignCount) {
  return mAuthrs->AddCredential(aAuthenticatorId, aCredentialId,
                                aIsResidentCredential, aRpId, aPrivateKey,
                                aUserHandle, aSignCount);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::GetCredentials(
    const nsACString& aAuthenticatorId,
    nsTArray<RefPtr<nsICredentialParameters>>& aRetval) {
  return mAuthrs->GetCredentials(aAuthenticatorId, aRetval);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::RemoveCredential(
    const nsACString& aAuthenticatorId, const nsACString& aCredentialId) {
  return mAuthrs->RemoveCredential(aAuthenticatorId, aCredentialId);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::RemoveAllCredentials(
    const nsACString& aAuthenticatorId) {
  return mAuthrs->RemoveAllCredentials(aAuthenticatorId);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::SetUserVerified(
    const nsACString& aAuthenticatorId, bool aIsUserVerified) {
  return mAuthrs->SetUserVerified(aAuthenticatorId, aIsUserVerified);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::Listen() { return mAuthrs->Listen(); }

NS_IMETHODIMP
StealthWaitingWebAuthnService::RunCommand(const nsACString& aCmd) {
  return mAuthrs->RunCommand(aCmd);
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::StartLogging() {
  return mAuthrs->StartLogging();
}

NS_IMETHODIMP
StealthWaitingWebAuthnService::StopLogging() { return mAuthrs->StopLogging(); }

}  // namespace

void StealthWebAuthnServiceAtBirth(nsCOMPtr<nsIWebAuthnService>& aAuthrs,
                                   nsCOMPtr<nsIWebAuthnService>& aPlatform) {
  // No thread check: the header says why.
  if (!gfx::StealthEngineActive()) {
    return;
  }
#ifdef XP_WIN
  if (!StealthDisplayIsCoreOwned()) {
    return;
  }
#endif
  const nsCOMPtr<nsIWebAuthnService> waiting =
      new StealthWaitingWebAuthnService(aAuthrs);
  aAuthrs = waiting;
  aPlatform = waiting;
}

}  // namespace mozilla::dom
