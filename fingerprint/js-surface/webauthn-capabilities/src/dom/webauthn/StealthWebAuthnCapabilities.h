/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_dom_StealthWebAuthnCapabilities_h
#define mozilla_dom_StealthWebAuthnCapabilities_h

// What a page reads of WebAuthn about the machine it runs on.
// - The client capabilities say what the Windows build can use (not what the
//   machine has). A declared machine answers as the Windows build; the argument
//   is the answer of the build at hand, which stands when the engine is off.
// - isUserVerifyingPlatformAuthenticatorAvailable() says whether Windows Hello
//   is set up on the machine. A declared machine answers what the core
//   declares, and the host's authenticator is not asked. It also takes the time
//   a page reads on that machine, which the core declares too.
// Header-only: the includers are PublicKeyCredential.cpp, WebAuthnService.cpp
// and WebAuthnTransactionParent.cpp.

#include <utility>

#include "StealthDeclarationGate.h"
#include "StealthDeclaredTimes.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "nsString.h"

namespace mozilla::dom {

inline bool StealthWindowsBuildCapability(bool aThisBuild) {
  return aThisBuild || gfx::StealthEngineActive();
}

// Answers in aAvailable and returns true when the machine is declared; returns
// false when the engine is off and the host answers. Read off the main thread
// (WebAuthnTransactionParent asks in a background task).
inline bool StealthDeclaredPlatformAuthenticator(bool* aAvailable) {
  if (!gfx::StealthEngineActive()) {
    return false;
  }
  *aAvailable = StaticPrefs::zoom_stealth_webauthn_platform_authenticator() > 0;
  return true;
}

// When a call of the browser made now ends; null when no time is declared
// (zoom.stealth.webauthn.uvpaa_first_ms 0 and uvpaa_ms with no list). In retail
// the first call loads webauthn.dll and asks Windows Hello (StealthDeclared
// Times.h). Main thread of the parent: the clock is one for the whole browser.
inline TimeStamp StealthDeclaredUvpaaDue() {
  nsAutoCString text;
  {
    auto lock = StaticPrefs::zoom_stealth_webauthn_uvpaa_ms();
    text = *lock;
  }
  static StealthDeclaredTimesClock clock;
  return StealthDeclaredDue(
      clock, StaticPrefs::zoom_stealth_webauthn_uvpaa_first_ms(), text);
}

// The resolver of RequestIsUVPAA, as a declared machine runs it: the same
// answer, when the declared time of the call has passed. Wrapped when the call
// arrives. Called and answered on the main thread: no thread waits.
template <typename Resolver>
auto StealthDeclaredUvpaaTime(Resolver&& aResolver) {
  return [due = StealthDeclaredUvpaaDue(),
          resolver = std::move(aResolver)](const bool& aValue) {
    StealthAnswerWhenDue(due, "WebAuthnTransactionParent::DeclaredUvpaaTime",
                         [resolver, value = bool(aValue)]() {
                           resolver(value);
                         });
  };
}

}  // namespace mozilla::dom

#endif
