/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include <algorithm>
#include <cstdint>

namespace mozilla {

// The shortest silence after which nsScreencastService.cpp repeats the last frame of a screencast (why it repeats one: there).
constexpr uint32_t kHeartbeatMs = 250;

// The silence, in ms, after which the last frame is repeated at the rate the caller asked for: kHeartbeatMs, or the period of the rate
// when that is longer. aFps is never 0: Start refuses it.
constexpr double HeartbeatAgeMs(uint32_t aFps) {
  return std::max(double(kHeartbeatMs), 1000.0 / double(aFps));
}

}  // namespace mozilla
