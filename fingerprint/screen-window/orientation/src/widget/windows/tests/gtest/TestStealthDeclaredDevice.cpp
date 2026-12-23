/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The device states a declared machine never reads from the host: tablet mode
// and the screen orientation lock.

#include "StealthOrientationLock.h"
#include "StealthTabletMode.h"
#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/ScopeExit.h"

using namespace mozilla;

namespace {
enum class TabletState { Unknown, Off, On };
const char* const kSeed = "zoom.stealth.fpp.hw_seed";
}  // namespace

TEST(StealthTabletMode, ADeclaredMachineIsNotInTabletMode)
{
  auto restore = MakeScopeExit([] { Preferences::ClearUser(kSeed); });
  Preferences::SetInt(kSeed, 7);
  TabletState state = TabletState::On;
  EXPECT_TRUE(widget::StealthTabletModeDeclared(state));
  EXPECT_EQ(state, TabletState::Off);
}

TEST(StealthTabletMode, TheEngineOffLeavesTheHostAnswer)
{
  Preferences::ClearUser(kSeed);
  TabletState state = TabletState::Unknown;
  EXPECT_FALSE(widget::StealthTabletModeDeclared(state));
  EXPECT_EQ(state, TabletState::Unknown);
}

TEST(StealthOrientationLock, ADeclaredMachineRefusesTheLock)
{
  auto restore = MakeScopeExit([] { Preferences::ClearUser(kSeed); });
  Preferences::SetInt(kSeed, 7);
  EXPECT_TRUE(hal_impl::StealthOrientationLockRefused());
}

TEST(StealthOrientationLock, TheEngineOffLeavesTheHostAnswer)
{
  Preferences::ClearUser(kSeed);
  EXPECT_FALSE(hal_impl::StealthOrientationLockRefused());
}
