/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The time a declared machine takes to answer
// isUserVerifyingPlatformAuthenticatorAvailable()
// (StealthWebAuthnCapabilities.h): when a call ends, and what the resolver of
// RequestIsUVPAA does with the answer.

#include <functional>

#include "StealthWebAuthnCapabilities.h"

#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/TimeStamp.h"
#include "nsThreadUtils.h"

using namespace mozilla;
using namespace mozilla::dom;

namespace {

struct StealthUvpaaTimes {
  StealthUvpaaTimes(uint32_t aFirstMs, const char* aLaterMs) {
    Preferences::SetUint("zoom.stealth.webauthn.uvpaa_first_ms", aFirstMs);
    Preferences::SetCString("zoom.stealth.webauthn.uvpaa_ms", aLaterMs);
  }
  ~StealthUvpaaTimes() {
    Preferences::ClearUser("zoom.stealth.webauthn.uvpaa_first_ms");
    Preferences::ClearUser("zoom.stealth.webauthn.uvpaa_ms");
  }
};

double StealthUvpaaMs(TimeStamp aFrom, TimeStamp aTo) {
  return (aTo - aFrom).ToMilliseconds();
}

}  // namespace

TEST(StealthWebAuthnCapabilities, WithNoDeclaredTimeTheAnswerIsNotDelayed)
{
  {
    StealthUvpaaTimes declared(0, "not a list");
    EXPECT_TRUE(StealthDeclaredUvpaaDue().IsNull());
  }
  StealthUvpaaTimes declared(0, "");
  EXPECT_TRUE(StealthDeclaredUvpaaDue().IsNull());
  int answers = 0;
  std::function<void(const bool&)> resolver = [&answers](const bool& aValue) {
    answers += aValue ? 1 : 100;
  };
  resolver = StealthDeclaredUvpaaTime(std::move(resolver));
  resolver(true);
  EXPECT_EQ(answers, 1);
}

TEST(StealthWebAuthnCapabilities, WithADeclaredTimeTheSameAnswerComesLater)
{
  StealthUvpaaTimes declared(20, "20");
  bool done = false;
  bool value = false;
  const TimeStamp start = TimeStamp::Now();
  TimeStamp end;
  std::function<void(const bool&)> resolver = [&](const bool& aValue) {
    value = aValue;
    end = TimeStamp::Now();
    done = true;
  };
  resolver = StealthDeclaredUvpaaTime(std::move(resolver));
  resolver(true);
  EXPECT_FALSE(done);
  SpinEventLoopUntil("StealthWebAuthnCapabilities: the answer came"_ns,
                     [&] { return done; });
  EXPECT_TRUE(value);
  // A timer may fire a fraction of a millisecond early.
  EXPECT_GE(StealthUvpaaMs(start, end), 19);
}
