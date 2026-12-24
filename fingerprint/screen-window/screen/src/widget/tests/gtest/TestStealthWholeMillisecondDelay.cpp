/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "gtest/gtest.h"

#include "../../../gfx/thebes/StealthWholeMillisecondDelay.h"

#if defined(XP_LINUX)
#  include "SoftwareVsyncSource.h"
#  include "mozilla/Monitor.h"
#  include "mozilla/RefPtr.h"
#  include "mozilla/TimeStamp.h"
#  include "mozilla/VsyncDispatcher.h"
#  include "nsTArray.h"
#endif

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

// The software vsync source itself. A vsync is reported at its scheduled time,
// or at the time its task runs when that is earlier, so a task that runs before
// its time shortens the interval. With the delay rounded up no task does, on a
// loaded machine either: a late one only puts the next time further on.
//
// Linux only: the clock the delayed task waits on counts microseconds there. On
// Windows it counts the ticks of the system timer, several milliseconds long,
// and a task can run that much before its time whatever delay it was given.
#if defined(XP_LINUX)

namespace {

constexpr size_t kVsyncs = 60;

class VsyncTimes final : public mozilla::VsyncObserver {
  NS_INLINE_DECL_THREADSAFE_REFCOUNTING(VsyncTimes, override)

 public:
  void NotifyVsync(const mozilla::VsyncEvent& aVsync) override {
    mozilla::MonitorAutoLock lock(mMonitor);
    if (mTimes.Length() < kVsyncs) {
      mTimes.AppendElement(aVsync.mTime);
      mMonitor.Notify();
    }
  }

  // The limit only keeps a source that stopped from hanging the test.
  nsTArray<mozilla::TimeStamp> Wait() {
    mozilla::MonitorAutoLock lock(mMonitor);
    while (mTimes.Length() < kVsyncs) {
      if (lock.Wait(TimeDuration::FromSeconds(30)) ==
          mozilla::CVStatus::Timeout) {
        break;
      }
    }
    return mTimes.Clone();
  }

 private:
  ~VsyncTimes() = default;

  mozilla::Monitor mMonitor MOZ_UNANNOTATED{"VsyncTimes"};
  nsTArray<mozilla::TimeStamp> mTimes;
};

}  // namespace

TEST(StealthSoftwareVsync, NoVsyncComesSoonerThanThePeriod)
{
  const TimeDuration period = TimeDuration::FromMilliseconds(16.6);
  // One tick of the clock the delayed task waits on: it drops what is under a
  // microsecond, which TimeStamp keeps.
  const TimeDuration tick = TimeDuration::FromMicroseconds(1);

  RefPtr<mozilla::gfx::SoftwareVsyncSource> source =
      new mozilla::gfx::SoftwareVsyncSource(period);
  RefPtr<mozilla::VsyncDispatcher> dispatcher =
      new mozilla::VsyncDispatcher(source);
  RefPtr<VsyncTimes> observer = new VsyncTimes();

  dispatcher->AddVsyncObserver(observer);
  const nsTArray<mozilla::TimeStamp> times = observer->Wait();
  dispatcher->RemoveVsyncObserver(observer);
  source->Shutdown();

  ASSERT_EQ(times.Length(), kVsyncs);
  for (size_t i = 1; i < times.Length(); ++i) {
    EXPECT_GE((times[i] - times[i - 1] + tick).ToMilliseconds(),
              period.ToMilliseconds())
        << "interval " << i;
  }
}

#endif  // XP_LINUX
