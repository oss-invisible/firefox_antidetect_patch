/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "gtest/gtest.h"

#include "../../../gfx/thebes/StealthWholeMillisecondDelay.h"

using mozilla::TimeDuration;
using mozilla::gfx::StealthWholeMillisecondDelay;

// What PostDelayedTask receives: the double of milliseconds, truncated to int.
static int Asked(double aMilliseconds) {
  return static_cast<int>(StealthWholeMillisecondDelay(
                              TimeDuration::FromMilliseconds(aMilliseconds))
                              .ToMilliseconds());
}

TEST(StealthWholeMillisecondDelay, AFractionIsRoundedUp)
{
  EXPECT_EQ(17, Asked(16.667));
}

TEST(StealthWholeMillisecondDelay, AWholeNumberStaysAsItIs)
{
  EXPECT_EQ(17, Asked(17.0));
  EXPECT_EQ(0, Asked(0.0));
}

TEST(StealthWholeMillisecondDelay, ADelayInThePastIsZero)
{
  EXPECT_EQ(0, Asked(-0.5));
  EXPECT_EQ(0, Asked(-20.0));
}
