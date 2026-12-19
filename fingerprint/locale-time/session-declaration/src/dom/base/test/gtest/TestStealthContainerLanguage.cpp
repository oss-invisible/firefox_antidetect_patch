/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The language a context declares is the language of its opener, then of its
// container (its userContextId), in every reading that has no field of its own
// to ask: the first realm of a popup, navigator.languages of a popup read at
// once, and a worker born with no language from its owner
// (fingerprint/locale-time/session-declaration, fingerprint/locale-time/
// workers). The container's languages are the pref
// `stealthfox.locale.containers`, written by Juggler:
// `<userContextId>=<Accept-Language list>` entries separated by `|`.

#include "StealthWorkerDeclaration.h"
#include "gtest/gtest.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "mozilla/dom/BrowsingContext.h"
#include "mozilla/dom/StealthSessionDeclaration.h"
#include "mozilla/dom/WorkerLoadInfo.h"
#include "mozilla/intl/StealthSessionPrefs.h"
#include "nsString.h"

// In the namespace itself, not by using-directives: this file shares a unified
// translation unit with others that have their own, and its helpers carry
// "Language" in their names for the same reason.
namespace mozilla::dom {

namespace {

// The session's language and the containers' languages, as the core and
// Juggler write them, for the life of a test.
struct SessionLanguagePref {
  explicit SessionLanguagePref(const char* aLanguage) {
    Preferences::SetCString("juggler.locale.override", aLanguage);
  }
  ~SessionLanguagePref() { Preferences::ClearUser("juggler.locale.override"); }
};

struct ContainerLanguagesPref {
  explicit ContainerLanguagesPref(const char* aMap) {
    Preferences::SetCString("stealthfox.locale.containers", aMap);
  }
  ~ContainerLanguagesPref() {
    Preferences::ClearUser("stealthfox.locale.containers");
  }
};

// What a worker of container `aUserContextId` is born with when its owner
// carries no language: the list, and navigator.languages of the worker.
WorkerLoadInfo WorkerOfContainerLanguage(uint32_t aUserContextId) {
  WorkerLoadInfo info;
  info.mOriginAttributes.mUserContextId = aUserContextId;
  StealthDeclareWorkerLanguageAndZone(info);
  return info;
}

nsCString JoinedLanguages(const nsTArray<nsString>& aLanguages) {
  nsCString joined;
  for (const nsString& language : aLanguages) {
    joined.Append('[');
    joined.Append(NS_ConvertUTF16toUTF8(language));
    joined.Append(']');
  }
  return joined;
}

// A context with no window, as BrowsingContext::CreateIndependent makes it
// (TestStealthNavigation.cpp does the same).
BrowsingContext::CreateDetachedOptions WindowlessLanguageOptions() {
  BrowsingContext::CreateDetachedOptions options;
  options.windowless = true;
  return options;
}

// A top-level context of container `aUserContextId`, with no opener.
already_AddRefed<BrowsingContext> CreateLanguageTop(uint32_t aUserContextId) {
  RefPtr<BrowsingContext> top = BrowsingContext::CreateDetached(
      nullptr, nullptr, nullptr, u""_ns, BrowsingContext::Type::Content,
      WindowlessLanguageOptions());
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  MOZ_ALWAYS_SUCCEEDS(top->SetOriginAttributes(attrs));
  top->EnsureAttached();
  return top.forget();
}

// The two ways a page reads the language of a context: Intl of the realm
// (GetDeclaredLanguage) and navigator.languages (Navigator::GetLanguages,
// which asks StealthDeclaredLanguageOverride with the field of the top).
nsCString IntlLanguageOf(BrowsingContext* aContext) {
  nsCString language;
  GetDeclaredLanguage(aContext, language);
  return language;
}

nsCString NavigatorLanguageOf(BrowsingContext* aContext) {
  BrowsingContext* top = aContext->Top();
  return StealthDeclaredLanguageOverride(aContext, top->GetLanguageOverride());
}

void ClearLanguageField(BrowsingContext* aContext) {
  ASSERT_EQ(aContext->SetLanguageOverride(""_ns), NS_OK);
}

}  // namespace

// L1: a worker born with no language from its owner takes its container's.

TEST(StealthContainerLanguage, AWorkerWithNoOwnerLanguageTakesItsContainersLanguage)
{
  SessionLanguagePref session("it-IT, it, en-US, en");
  ContainerLanguagesPref containers("7=de-DE, de, en-US, en|17=ja-JP, ja");
  WorkerLoadInfo info = WorkerOfContainerLanguage(7);
  EXPECT_TRUE(
      info.mLanguageOverrideLocale.EqualsLiteral("de-DE, de, en-US, en"));
  EXPECT_TRUE(JoinedLanguages(info.mLanguageOverride)
                  .EqualsLiteral("[de-DE][de][en-US][en]"));
  WorkerLoadInfo japanese = WorkerOfContainerLanguage(17);
  EXPECT_TRUE(japanese.mLanguageOverrideLocale.EqualsLiteral("ja-JP, ja"));
  // Control: a container that has no entry (and "1" is not "17") falls to the
  // session's list.
  WorkerLoadInfo other = WorkerOfContainerLanguage(1);
  EXPECT_TRUE(
      other.mLanguageOverrideLocale.EqualsLiteral("it-IT, it, en-US, en"));
  EXPECT_TRUE(JoinedLanguages(other.mLanguageOverride)
                  .EqualsLiteral("[it-IT][it][en-US][en]"));
}

// L2: the language of a popup read at once by its opener, while its own field
// is still empty. The field is cleared after the context attaches, because
// attaching seeds it.

TEST(StealthContainerLanguage, APopupReadsItsOpenersLanguageBeforeAnythingElse)
{
  SessionLanguagePref session("it-IT, it");
  RefPtr<BrowsingContext> opener = CreateLanguageTop(0);
  ASSERT_EQ(opener->SetLanguageOverride("de-DE, de"_ns), NS_OK);

  RefPtr<BrowsingContext> popup = BrowsingContext::CreateDetached(
      nullptr, opener, nullptr, u""_ns, BrowsingContext::Type::Content,
      WindowlessLanguageOptions());
  popup->EnsureAttached();
  // What the popup is born with is what its opener declares, not the session's.
  EXPECT_TRUE(popup->GetLanguageOverride().EqualsLiteral("de-DE, de"));
  // And an empty field reads the same, by both ways.
  ClearLanguageField(popup);
  EXPECT_TRUE(popup->GetLanguageOverride().IsEmpty());
  EXPECT_TRUE(IntlLanguageOf(popup).EqualsLiteral("de-DE, de"));
  EXPECT_TRUE(NavigatorLanguageOf(popup).EqualsLiteral("de-DE, de"));
}

// L3: a context with no opener reads its container's language.

TEST(StealthContainerLanguage, AContextWithNoOpenerReadsItsContainersLanguage)
{
  SessionLanguagePref session("it-IT, it");
  ContainerLanguagesPref containers("7=de-DE, de, en-US, en|17=ja-JP, ja");
  RefPtr<BrowsingContext> top = CreateLanguageTop(7);
  EXPECT_TRUE(top->GetLanguageOverride().EqualsLiteral("de-DE, de, en-US, en"));
  ClearLanguageField(top);
  EXPECT_TRUE(IntlLanguageOf(top).EqualsLiteral("de-DE, de, en-US, en"));
  EXPECT_TRUE(NavigatorLanguageOf(top).EqualsLiteral("de-DE, de, en-US, en"));
}

// L4: control, a container with no entry reads the session's.

TEST(StealthContainerLanguage, AContextOfNoContainerEntryReadsTheSessionsLanguage)
{
  SessionLanguagePref session("it-IT, it");
  ContainerLanguagesPref containers("7=de-DE, de");
  RefPtr<BrowsingContext> top = CreateLanguageTop(1);
  ClearLanguageField(top);
  EXPECT_TRUE(IntlLanguageOf(top).EqualsLiteral("it-IT, it"));
  EXPECT_TRUE(NavigatorLanguageOf(top).EqualsLiteral("it-IT, it"));
}

// L5: the function of a string, and the edge cases of the map.

namespace {

nsCString LanguageOf(const char* aMap, uint32_t aUserContextId, bool* aFound) {
  nsCString language;
  *aFound = intl::ContainerLanguage(nsDependentCString(aMap), aUserContextId,
                                    language);
  return language;
}

}  // namespace

TEST(StealthContainerLanguage, AnIdMatchesWholeOrNotAtAll)
{
  bool found;
  EXPECT_TRUE(LanguageOf("12=de-DE", 12, &found).EqualsLiteral("de-DE"));
  EXPECT_TRUE(found);
  // "1" is not "12", and "2" is not either.
  LanguageOf("12=de-DE", 1, &found);
  EXPECT_FALSE(found);
  LanguageOf("12=de-DE", 2, &found);
  EXPECT_FALSE(found);
}

TEST(StealthContainerLanguage, TheWholeListOfAnEntryIsTheValue)
{
  bool found;
  EXPECT_TRUE(LanguageOf("7=fr-FR, fr;q=0.9|9=ja-JP", 7, &found)
                  .EqualsLiteral("fr-FR, fr;q=0.9"));
  EXPECT_TRUE(found);
  EXPECT_TRUE(LanguageOf("7=fr-FR, fr;q=0.9|9=ja-JP", 9, &found)
                  .EqualsLiteral("ja-JP"));
  EXPECT_TRUE(found);
}

TEST(StealthContainerLanguage, AMalformedEntryIsSkippedAndTheRestIsRead)
{
  bool found;
  const char* map = "=x|x=de|7|7=|5a=de|4294967296=de||9=ja-JP";
  for (uint32_t id : {5u, 7u, 4294967295u, 0u}) {
    LanguageOf(map, id, &found);
    EXPECT_FALSE(found) << id;
  }
  EXPECT_TRUE(LanguageOf(map, 9, &found).EqualsLiteral("ja-JP"));
  EXPECT_TRUE(found);
}

TEST(StealthContainerLanguage, AnEmptyMapAndAMissingEntryAnswerFalseAndLeaveTheLanguage)
{
  nsCString language("kept"_ns);
  EXPECT_FALSE(intl::ContainerLanguage(""_ns, 7, language));
  EXPECT_TRUE(language.EqualsLiteral("kept"));
  EXPECT_FALSE(intl::ContainerLanguage("8=de-DE"_ns, 7, language));
  EXPECT_TRUE(language.EqualsLiteral("kept"));
}

TEST(StealthContainerLanguage, TheFirstEntryOfAnIdWins)
{
  bool found;
  EXPECT_TRUE(
      LanguageOf("7=de-DE|7=ja-JP", 7, &found).EqualsLiteral("de-DE"));
  EXPECT_TRUE(found);
}

TEST(StealthContainerLanguage, TheValueStartsAfterTheFirstEqualsSign)
{
  bool found;
  EXPECT_TRUE(LanguageOf("7=de=DE", 7, &found).EqualsLiteral("de=DE"));
  EXPECT_TRUE(found);
}

// L6: a language in hand is kept, then the container's, then the session's.

TEST(StealthContainerLanguage, ALanguageInHandIsKeptThenTheContainersThenTheSessions)
{
  {
    SessionLanguagePref session("it-IT, it");
    ContainerLanguagesPref containers("7=de-DE, de");
    nsCString language("ja-JP"_ns);
    intl::OrContainerLanguage(7, language);
    EXPECT_TRUE(language.EqualsLiteral("ja-JP"));
    language.Truncate();
    intl::OrContainerLanguage(7, language);
    EXPECT_TRUE(language.EqualsLiteral("de-DE, de"));
    language.Truncate();
    intl::OrContainerLanguage(1, language);
    EXPECT_TRUE(language.EqualsLiteral("it-IT, it"));
  }
  // Nothing declared anywhere: empty, Mozilla's own path.
  nsCString language;
  intl::OrContainerLanguage(7, language);
  EXPECT_TRUE(language.IsEmpty());
}

}  // namespace mozilla::dom
