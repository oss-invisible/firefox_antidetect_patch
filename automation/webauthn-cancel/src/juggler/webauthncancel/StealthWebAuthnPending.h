/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include "nsIJugglerWebAuthnPending.h"

namespace mozilla::dom {

class WebAuthnTransactionParent;

// A friend of WebAuthnService and of WebAuthnTransactionParent: it reads which transaction the service runs as its modal operation and
// which actor holds it, and changes nothing in either.
class StealthWebAuthnPending final : public nsIJugglerWebAuthnPending {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERWEBAUTHNPENDING

  StealthWebAuthnPending() = default;

 private:
  ~StealthWebAuthnPending() = default;

  // The id of the transaction aActor holds when the service runs it as its modal operation, or 0.
  static uint64_t ModalTransactionOf(WebAuthnTransactionParent* aActor);
};

}  // namespace mozilla::dom
