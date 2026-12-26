/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_StealthDeclaredTimes_h
#define mozilla_StealthDeclaredTimes_h

// The time a page reads for a call the declared machine answers itself
// (isUserVerifyingPlatformAuthenticatorAvailable(), SpeechRecognition
// .available()): in the retail the first call costs the setting up and takes
// longer than the calls after it, which do not all take the same time. The
// core declares both, the first time and a list the others are drawn from, and
// no thread waits for either: the answer is a delayed runnable.
// Header-only.

#include <algorithm>
#include <cmath>
#include <utility>

#include "mozilla/RandomNum.h"
#include "mozilla/TimeStamp.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsThreadUtils.h"

namespace mozilla {

// A list of times as a pref holds it: whole milliseconds separated by commas,
// "1,2,16,3". A text that is anything else (an empty entry, a character that is
// not a digit, a time over a minute) is no list at all.
inline nsTArray<uint32_t> StealthParseDeclaredTimes(const nsACString& aText) {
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

// The clock of one kind of call, one for the whole browser. A call made while
// the first one is still out ends with it: on the retail library two calls made
// at once answer together, and a request on a connection that is still being
// set up goes when it is. Main thread.
class StealthDeclaredTimesClock {
 public:
  // When the call made at aNow ends. The first call takes aFirstMs; each one
  // after it takes an entry of aLaterMs drawn at random, and none with an empty
  // list. The list is the distribution of the declared machine and on a real PC
  // the order is chance: no sequence repeats within a browser or at the next
  // start. A time is not a byte of the page, so one seed need not give the same
  // one twice.
  // With aIdleMs, a call made longer than that after the last one ended pays
  // the first time again, as a connection that was closed for being idle is set
  // up again; 0 is what is paid once in the life of the browser.
  TimeStamp DueTime(TimeStamp aNow, uint32_t aFirstMs,
                    const nsTArray<uint32_t>& aLaterMs, uint32_t aIdleMs = 0) {
    if (aIdleMs && !mLastDue.IsNull() &&
        aNow - mLastDue > TimeDuration::FromMilliseconds(aIdleMs)) {
      mFirstDue = TimeStamp();
    }
    TimeStamp due;
    if (mFirstDue.IsNull()) {
      mFirstDue = aNow + TimeDuration::FromMilliseconds(aFirstMs);
      due = mFirstDue;
    } else {
      const uint32_t ms =
          aLaterMs.IsEmpty()
              ? 0
              : aLaterMs[RandomUint64OrDie() % aLaterMs.Length()];
      due = std::max(mFirstDue, aNow + TimeDuration::FromMilliseconds(ms));
    }
    mLastDue = mLastDue.IsNull() ? due : std::max(mLastDue, due);
    return due;
  }

 private:
  TimeStamp mFirstDue;
  TimeStamp mLastDue;
};

// When a call of the browser made now ends, from the two declared values; null
// when no time is declared (aFirstMs 0 and aLaterText with no list).
inline TimeStamp StealthDeclaredDue(StealthDeclaredTimesClock& aClock,
                                    uint32_t aFirstMs,
                                    const nsACString& aLaterText,
                                    uint32_t aIdleMs = 0) {
  const nsTArray<uint32_t> laterMs = StealthParseDeclaredTimes(aLaterText);
  if (!aFirstMs && laterMs.IsEmpty()) {
    return TimeStamp();
  }
  return aClock.DueTime(TimeStamp::Now(), aFirstMs, laterMs, aIdleMs);
}

// Runs aAnswer when aDue has passed: at once when it is null or already over,
// from a delayed runnable of this thread otherwise. aDue is taken when the call
// arrives, so that what this host takes to get the answer is inside the
// declared time and not on top of it.
template <typename Answer>
void StealthAnswerWhenDue(TimeStamp aDue, const char* aName, Answer&& aAnswer) {
  const double left =
      aDue.IsNull() ? 0 : (aDue - TimeStamp::Now()).ToMilliseconds();
  if (left <= 0) {
    aAnswer();
    return;
  }
  NS_DelayedDispatchToCurrentThread(
      NS_NewRunnableFunction(aName, std::forward<Answer>(aAnswer)),
      static_cast<uint32_t>(std::ceil(left)));
}

}  // namespace mozilla

#endif  // mozilla_StealthDeclaredTimes_h
