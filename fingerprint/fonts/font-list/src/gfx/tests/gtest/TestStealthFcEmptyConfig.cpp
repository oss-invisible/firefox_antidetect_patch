/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// Fontconfig without the host (Linux only): the current configuration is an
// empty one, with no configuration file, no font directory, no cache directory
// and no system font, and it stays so. Stock Firefox loads the host's
// configuration, which has all of them, so every case fails without the hooks.

#include "gtest/gtest.h"

#include <fontconfig/fontconfig.h>

#include "StealthFcEmptyConfig.h"
#include "gfxPlatform.h"
#include "gfxPlatformFontList.h"

namespace {

int SetCount(FcConfig* aConfig, FcSetName aSet) {
  FcFontSet* set = FcConfigGetFonts(aConfig, aSet);
  return set ? set->nfont : 0;
}

// Every face FcFontList finds on an empty pattern. FcFontList keeps one entry per
// distinct value of the requested objects, so FC_FILE alone counts files (a .ttc
// collection is one); FC_FILE + FC_INDEX counts faces, as FcFontSet::nfont does.
int ListedFonts(FcConfig* aConfig) {
  FcPattern* pattern = FcPatternCreate();
  FcObjectSet* objects = FcObjectSetBuild(FC_FILE, FC_INDEX, nullptr);
  FcFontSet* fonts = FcFontList(aConfig, pattern, objects);
  int n = fonts ? fonts->nfont : -1;
  if (fonts) {
    FcFontSetDestroy(fonts);
  }
  FcObjectSetDestroy(objects);
  FcPatternDestroy(pattern);
  return n;
}

// The strings of a list fontconfig hands out (and owns until FcStrListDone).
int CountStrings(FcStrList* aList) {
  int n = 0;
  if (aList) {
    while (FcStrListNext(aList)) {
      ++n;
    }
    FcStrListDone(aList);
  }
  return n;
}

// What the configuration was read from, where it looks for fonts and where it
// keeps its caches: the three places the host reaches the process through.
int ConfigFiles(FcConfig* aConfig) {
  return CountStrings(FcConfigGetConfigFiles(aConfig));
}
int FontDirs(FcConfig* aConfig) {
  return CountStrings(FcConfigGetFontDirs(aConfig));
}
int CacheDirs(FcConfig* aConfig) {
  return CountStrings(FcConfigGetCacheDirs(aConfig));
}

}  // namespace

// First on purpose: no call to StealthFcEmptyConfig here, only the hooks. The
// platform font list's constructor (and nsLookAndFeel's, before FcInit) must
// already have installed the empty configuration.
TEST(StealthFcEmptyConfig, HookedBeforeTheFontList)
{
  gfxPlatform::GetPlatform();
  ASSERT_TRUE(gfxPlatformFontList::PlatformFontList());
  FcConfig* current = FcConfigGetCurrent();
  ASSERT_TRUE(current);
  EXPECT_EQ(0, ConfigFiles(current));
  EXPECT_EQ(0, FontDirs(current));
  EXPECT_EQ(0, CacheDirs(current));
  EXPECT_EQ(0, SetCount(current, FcSetSystem));
  EXPECT_EQ(0, FcConfigGetRescanInterval(current));
  EXPECT_EQ(SetCount(current, FcSetApplication), ListedFonts(current));
}

TEST(StealthFcEmptyConfig, EmptyAndCurrent)
{
  FcConfig* config = StealthFcEmptyConfig();
  ASSERT_TRUE(config);
  EXPECT_EQ(config, FcConfigGetCurrent());
  EXPECT_EQ(0, ConfigFiles(config));
  EXPECT_EQ(0, FontDirs(config));
  EXPECT_EQ(0, CacheDirs(config));
  EXPECT_EQ(0, SetCount(config, FcSetSystem));
  EXPECT_EQ(SetCount(config, FcSetApplication), ListedFonts(config));
}

TEST(StealthFcEmptyConfig, IdempotentAndStaysEmpty)
{
  FcConfig* config = StealthFcEmptyConfig();
  ASSERT_TRUE(config);
  int appFonts = SetCount(config, FcSetApplication);

  EXPECT_EQ(config, StealthFcEmptyConfig());
  EXPECT_EQ(config, FcConfigGetCurrent());
  EXPECT_EQ(appFonts, SetCount(config, FcSetApplication));

  // Nothing fontconfig does by itself reloads the host's configuration.
  EXPECT_TRUE(FcInit());
  EXPECT_TRUE(FcInitBringUptoDate());
  EXPECT_TRUE(FcConfigUptoDate(nullptr));
  EXPECT_EQ(config, FcConfigGetCurrent());
  EXPECT_EQ(0, SetCount(FcConfigGetCurrent(), FcSetSystem));
  EXPECT_EQ(0, ConfigFiles(FcConfigGetCurrent()));
  EXPECT_EQ(0, FontDirs(FcConfigGetCurrent()));
  EXPECT_EQ(0, CacheDirs(FcConfigGetCurrent()));
  EXPECT_EQ(appFonts, ListedFonts(FcConfigGetCurrent()));
}

// The password character (StealthFcEmptyConfig.h): Windows' U+25CF whatever the
// look and feel holds. The cases call our functions with plain values, so no GDK
// entry is needed; the answer through LookAndFeel::GetPasswordCharacter is
// TestStealthPasswordCharacter.cpp.
TEST(StealthPasswordCharacterCore, BundleOnlyAnswersWindows)
{
  EXPECT_EQ(char16_t(0x25CF), kStealthWindowsPasswordCharacter);
  EXPECT_EQ(kStealthWindowsPasswordCharacter,
            StealthPasswordCharacterCore(true, u'*'));
}

// The negative control: what GTK (or the headless bullet) holds does not change
// the answer, so it is not read from the host and corrected.
TEST(StealthPasswordCharacterCore, DoesNotDependOnTheHeldCharacter)
{
  for (char16_t held : {u'*', char16_t(0x2022), char16_t(0x2731),
                        char16_t(0x25CF), char16_t(0)}) {
    EXPECT_EQ(kStealthWindowsPasswordCharacter,
              StealthPasswordCharacterCore(true, held))
        << "held U+" << std::hex << unsigned(held);
    EXPECT_EQ(kStealthWindowsPasswordCharacter, StealthPasswordCharacter(held))
        << "held U+" << std::hex << unsigned(held);
  }
}

// Outside bundle-only mode the held character is the answer (stock Firefox),
// so the two modes differ and the test fails if the condition is dropped.
TEST(StealthPasswordCharacterCore, NotBundleOnlyIsStock)
{
  EXPECT_EQ(u'*', StealthPasswordCharacterCore(false, u'*'));
  EXPECT_EQ(char16_t(0x2022), StealthPasswordCharacterCore(false, 0x2022));
  EXPECT_TRUE(StealthAnswersPasswordCharacter());
}
