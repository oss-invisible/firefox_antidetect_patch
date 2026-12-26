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

#include <algorithm>
#include <cmath>
#include <utility>

#include "StealthDeclarationGate.h"
#include "mozilla/RandomNum.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "mozilla/TimeStamp.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsThreadUtils.h"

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

// The times of the calls after the first one, as zoom.stealth.webauthn.uvpaa_ms
// holds them: whole milliseconds separated by commas, "1,2,16,3". A text that
// is anything else (an empty entry, a character that is not a digit, a time
// over a minute) is no list at all.
inline nsTArray<uint32_t> StealthParseUvpaaTimes(const nsACString& aText) {
  nsTArray<uint32_t> times;
  uint32_t value = 0;
  bool digits = false;
  for (const char* c = aText.BeginReading(); c != aText.EndReading(); ++c) {
    if (*c >= '0' && *c <= '9') {
      value = value * 10 + static_cast<uint32_t>(*c - '0');
      digits = true;
      if (value > 60000) {
        return nsTArray<uint32_t>();
      }
    } else if (*c == ',' && digits) {
      times.AppendElement(value);
      value = 0;
      digits = false;
    } else {
      return nsTArray<uint32_t>();
    }
  }
  if (!digits) {
    return nsTArray<uint32_t>();
  }
  times.AppendElement(value);
  return times;
}

// In retail the first isUserVerifyingPlatformAuthenticatorAvailable() of the
// browser loads webauthn.dll and asks Windows Hello, and takes longer than the
// calls after it, which do not all take the same time. A call made while the
// first one is still out ends with it: on the retail library two calls made at
// once answer together.
class StealthUvpaaClock {
 public:
  // When the call made at aNow ends. The first call takes aFirstMs; each one
  // after it takes an entry of aLaterMs drawn at random, and none with an empty
  // list. The list is the distribution of the declared machine and on a real PC
  // the order is chance: no sequence repeats within a browser or at the next
  // start. A time is not a byte of the page, so one seed need not give the same
  // one twice.
  TimeStamp DueTime(TimeStamp aNow, uint32_t aFirstMs,
                    const nsTArray<uint32_t>& aLaterMs) {
    if (mFirstDue.IsNull()) {
      mFirstDue = aNow + TimeDuration::FromMilliseconds(aFirstMs);
      return mFirstDue;
    }
    const uint32_t ms =
        aLaterMs.IsEmpty()
            ? 0
            : aLaterMs[RandomUint64OrDie() % aLaterMs.Length()];
    return std::max(mFirstDue, aNow + TimeDuration::FromMilliseconds(ms));
  }

 private:
  TimeStamp mFirstDue;
};

// When a call of the browser made now ends; null when no time is declared
// (zoom.stealth.webauthn.uvpaa_first_ms 0 and uvpaa_ms with no list). Main
// thread of the parent: the clock is one for the whole browser.
inline TimeStamp StealthDeclaredUvpaaDue() {
  const uint32_t firstMs = StaticPrefs::zoom_stealth_webauthn_uvpaa_first_ms();
  nsAutoCString text;
  {
    auto lock = StaticPrefs::zoom_stealth_webauthn_uvpaa_ms();
    text = *lock;
  }
  const nsTArray<uint32_t> laterMs = StealthParseUvpaaTimes(text);
  if (!firstMs && laterMs.IsEmpty()) {
    return TimeStamp();
  }
  static StealthUvpaaClock clock;
  return clock.DueTime(TimeStamp::Now(), firstMs, laterMs);
}

// The resolver of RequestIsUVPAA, as a declared machine runs it: the same
// answer, when the declared time of the call has passed. Wrapped when the call
// arrives, so that what this host takes to get the answer is inside the
// declared time and not on top of it. Called and answered on the main thread,
// from a delayed runnable: no thread waits.
template <typename Resolver>
auto StealthDeclaredUvpaaTime(Resolver&& aResolver) {
  return [due = StealthDeclaredUvpaaDue(),
          resolver = std::move(aResolver)](const bool& aValue) {
    const double left =
        due.IsNull() ? 0 : (due - TimeStamp::Now()).ToMilliseconds();
    if (left <= 0) {
      resolver(aValue);
      return;
    }
    NS_DelayedDispatchToCurrentThread(
        NS_NewRunnableFunction(
            "WebAuthnTransactionParent::DeclaredUvpaaTime",
            [resolver, value = bool(aValue)]() { resolver(value); }),
        static_cast<uint32_t>(std::ceil(left)));
  };
}

}  // namespace mozilla::dom

#endif
