/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// `voiceschanged` for a change of the declared voices
// (fingerprint/media/speech-voices). The list is the pref
// zoom.stealth.voices.list; a SpeechSynthesis calls StealthObserveDeclaredVoices
// from its constructor, and a change of the pref reaches it as the retail's own
// topic "synth-voices-changed", which Mozilla's branch of SpeechSynthesis::Observe
// turns into the event. The observer here stands in for the SpeechSynthesis: the
// same interfaces (nsIObserver, weak reference) and nothing else.

#include "StealthSpeechVoices.h"
#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "nsIObserver.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsWeakReference.h"

// In the namespace itself, not by using-directives: this file shares a unified
// translation unit with others that have their own.
namespace mozilla::dom {

namespace {

class StealthVoicesTestObserver final : public nsIObserver,
                                        public nsSupportsWeakReference {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIOBSERVER

  // The topic of each call, and whether it came with a subject and data (the
  // registry's call has none).
  nsTArray<nsCString> mTopics;
  bool mHadSubjectOrData = false;

 private:
  ~StealthVoicesTestObserver() = default;
};

NS_IMPL_ISUPPORTS(StealthVoicesTestObserver, nsIObserver,
                  nsISupportsWeakReference)

NS_IMETHODIMP
StealthVoicesTestObserver::Observe(nsISupports* aSubject, const char* aTopic,
                                   const char16_t* aData) {
  mTopics.AppendElement(nsDependentCString(aTopic));
  mHadSubjectOrData = mHadSubjectOrData || aSubject || aData;
  return NS_OK;
}

// The declared list, as Juggler writes it, put back at the end of a test.
struct StealthDeclaredVoicesPref {
  explicit StealthDeclaredVoicesPref(const char* aList) { Set(aList); }
  ~StealthDeclaredVoicesPref() {
    Preferences::ClearUser("zoom.stealth.voices.list");
  }
  void Set(const char* aList) {
    Preferences::SetCString("zoom.stealth.voices.list", aList);
  }
};

}  // namespace

TEST(StealthSpeechVoices, AChangeOfTheDeclaredListSaysVoicesChangedOncePerChange)
{
  RefPtr<StealthVoicesTestObserver> observer = new StealthVoicesTestObserver();
  StealthObserveDeclaredVoices(observer);

  StealthDeclaredVoicesPref list("Microsoft Zira|en-US|1|1");
  ASSERT_EQ(observer->mTopics.Length(), 1u);
  EXPECT_TRUE(observer->mTopics[0].EqualsLiteral("synth-voices-changed"));
  EXPECT_FALSE(observer->mHadSubjectOrData);

  // The same list again is no change: a retail Firefox says nothing then.
  list.Set("Microsoft Zira|en-US|1|1");
  EXPECT_EQ(observer->mTopics.Length(), 1u);

  // Another list is another change.
  list.Set("Microsoft David|en-US|0|1");
  ASSERT_EQ(observer->mTopics.Length(), 2u);
  EXPECT_TRUE(observer->mTopics[1].EqualsLiteral("synth-voices-changed"));
}

// Negative controls: what is not the declared list says nothing, and an object
// that never called StealthObserveDeclaredVoices is not told.

TEST(StealthSpeechVoices, AnotherPrefAndAnObserverNeverRegisteredHearNothing)
{
  RefPtr<StealthVoicesTestObserver> registered = new StealthVoicesTestObserver();
  RefPtr<StealthVoicesTestObserver> never = new StealthVoicesTestObserver();
  StealthObserveDeclaredVoices(registered);

  Preferences::SetCString("juggler.locale.override", "ja-JP");
  EXPECT_EQ(registered->mTopics.Length(), 0u);
  Preferences::ClearUser("juggler.locale.override");

  StealthDeclaredVoicesPref list("Microsoft Haruka|ja-JP|1|1");
  EXPECT_EQ(registered->mTopics.Length(), 1u);
  EXPECT_EQ(never->mTopics.Length(), 0u);
}

TEST(StealthSpeechVoices, AnObserverThatIsGoneIsDroppedAndTheOthersAreStillTold)
{
  RefPtr<StealthVoicesTestObserver> kept = new StealthVoicesTestObserver();
  RefPtr<StealthVoicesTestObserver> gone = new StealthVoicesTestObserver();
  StealthObserveDeclaredVoices(gone);
  StealthObserveDeclaredVoices(kept);
  gone = nullptr;

  StealthDeclaredVoicesPref list("Microsoft Elsa|it-IT|1|1");
  EXPECT_EQ(kept->mTopics.Length(), 1u);
  list.Set("Microsoft Zira|en-US|1|1");
  EXPECT_EQ(kept->mTopics.Length(), 2u);
}

}  // namespace mozilla::dom
