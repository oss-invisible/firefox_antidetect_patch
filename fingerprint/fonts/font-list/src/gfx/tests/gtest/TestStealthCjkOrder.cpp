/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The CJK fallback order of a content process whose container has a language of
// its own (StealthCjkOrder.h): Mozilla's FontPrefs::Init computes the order of
// a Firefox of that language; a container with no list of its own keeps the
// computation from the browser's values; a list changed while the process lives
// reflows the pages only when the order changes. The expected orders are the
// language of the list first, then the default of
// font.cjk_pref_fallback_order (zh-cn, zh-hk, zh-tw, ja, ko).

#include "gtest/gtest.h"

#include "StealthCjkOrder.h"
#include "gfxPlatform.h"
#include "gfxPlatformFontList.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/Services.h"
#include "mozilla/dom/RemoteType.h"
#include "nsIObserver.h"
#include "nsIObserverService.h"
#include "nsTArray.h"

using mozilla::Preferences;
using mozilla::dom::RemoteType;

namespace {

const char kAccept[] = "intl.accept_languages";
const char kContainers[] = "stealthfox.language.containers";

// The order in which a CJK character of text with no `lang` asks the pref fonts.
nsTArray<eFontPrefLang> Order() {
  eFontPrefLang langs[kMaxLenPrefLangList];
  uint32_t length = 0;
  gfxPlatformFontList::PlatformFontList()->GetLangPrefs(
      langs, length, eFontPrefLang_CJKSet, eFontPrefLang_Others);
  return nsTArray<eFontPrefLang>(langs, length);
}

void Recompute() {
  gfxPlatformFontList::PlatformFontList()->ClearLangGroupPrefFonts();
}

// The browser's accept list for the length of a case, and the containers' lists
// given to it. Nothing of either is left after it, so the FontPrefs of the
// process follow the browser's values again.
class ScopedLanguages {
 public:
  explicit ScopedLanguages(const char* aBrowser) {
    gfxPlatform::GetPlatform();
    Preferences::ClearUser(kContainers);
    Preferences::SetCString(kAccept, aBrowser);
    Recompute();
  }
  ~ScopedLanguages() {
    Preferences::ClearUser(kContainers);
    Preferences::ClearUser(kAccept);
    Recompute();
  }
  void Containers(const char* aLists) {
    Preferences::SetCString(kContainers, aLists);
  }
};

// What ContentChild::RecvSetRemoteType tells a process of this container.
void Serve(uint32_t aUserContextId) {
  mozilla::OriginAttributes attributes;
  attributes.mUserContextId = aUserContextId;
  StealthCjkProcessContainer(RemoteType::SharedWeb(attributes));
}

// The pages of this process are laid out again on "font-info-updated".
class ReflowCounter final : public nsIObserver {
 public:
  NS_DECL_ISUPPORTS
  NS_IMETHOD Observe(nsISupports* aSubject, const char* aTopic,
                     const char16_t* aData) override {
    ++mCount;
    return NS_OK;
  }
  uint32_t mCount = 0;

 private:
  ~ReflowCounter() = default;
};

NS_IMPL_ISUPPORTS(ReflowCounter, nsIObserver)

}  // namespace

TEST(StealthCjkOrder, AContainerWithItsOwnListHasTheOrderOfItsLanguage)
{
  {
    ScopedLanguages languages("ja, en-US, en");
    languages.Containers("5=de-DE, de, en-US, en");
    Serve(5);
    // No CJK language in the list: the order of the fallback pref.
    const nsTArray<eFontPrefLang> german = {
        eFontPrefLang_ChineseCN, eFontPrefLang_ChineseHK,
        eFontPrefLang_ChineseTW, eFontPrefLang_Japanese,
        eFontPrefLang_Korean,    eFontPrefLang_Others};
    EXPECT_EQ(Order(), german);
  }
  {
    ScopedLanguages languages("de-DE, de, en-US, en");
    languages.Containers("7=ja, en-US, en");
    Serve(7);
    const nsTArray<eFontPrefLang> japanese = {
        eFontPrefLang_Japanese,  eFontPrefLang_ChineseCN,
        eFontPrefLang_ChineseHK, eFontPrefLang_ChineseTW,
        eFontPrefLang_Korean,    eFontPrefLang_Others};
    EXPECT_EQ(Order(), japanese);
  }
}

TEST(StealthCjkOrder, AContainerWithoutAListKeepsTheBrowsersComputation)
{
  ScopedLanguages languages("ja, en-US, en");
  const nsTArray<eFontPrefLang> browser = Order();
  ASSERT_EQ(browser[0], eFontPrefLang_Japanese);

  languages.Containers("5=de-DE, de, en-US, en|3=ja, en-US, en");
  // A container with no entry.
  Serve(9);
  Recompute();
  EXPECT_EQ(Order(), browser);
  // A container with the browser's own languages, as the default context.
  Serve(3);
  Recompute();
  EXPECT_EQ(Order(), browser);
}

TEST(StealthCjkOrder, AListChangedWhileTheProcessLivesReflowsOnlyForANewOrder)
{
  ScopedLanguages languages("ja, en-US, en");
  languages.Containers("5=de-DE, de, en-US, en");
  Serve(5);

  nsCOMPtr<nsIObserverService> observers =
      mozilla::services::GetObserverService();
  RefPtr<ReflowCounter> reflows = new ReflowCounter();
  observers->AddObserver(reflows, "font-info-updated", false);

  // Another language with the same order.
  languages.Containers("5=fr-FR, fr, en-US, en");
  EXPECT_EQ(reflows->mCount, 0u);
  // The list of another container.
  languages.Containers("5=fr-FR, fr, en-US, en|8=ko, en-US, en");
  EXPECT_EQ(reflows->mCount, 0u);
  // Another order.
  languages.Containers("5=ko, en-US, en|8=ko, en-US, en");
  EXPECT_EQ(reflows->mCount, 1u);
  EXPECT_EQ(Order()[0], eFontPrefLang_Korean);

  observers->RemoveObserver(reflows, "font-info-updated");
}
