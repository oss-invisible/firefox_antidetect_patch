/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The hooks of fingerprint/fonts/font-list (StealthFontListHooks.h) that read
// nothing but their arguments, and the face made of a bundled file.
//
// None of the pure ones needs the bundle on disk. This file is included by the
// one gtest file that runs on each platform (TestStealthFcFontList.cpp on Linux,
// TestStealthBundledCollection.cpp on Windows: gfx/tests/gtest/moz.build lists
// those two and not this one), so the tests run on both. The ones that read the
// manifest are in TestStealthFcFontList.cpp (the Linux gtest run reads it).

#ifndef GFX_TESTSTEALTHFONTLISTHOOKS_H
#define GFX_TESTSTEALTHFONTLISTHOOKS_H

#include "gtest/gtest.h"

#include "SharedFontList-impl.h"
#include "StealthFontListHooks.h"
#include "gfxFont.h"
#include "gfxFontEntry.h"
#include "gfxPlatform.h"
#include "gfxPlatformFontList.h"
#include "gfxFontUtils.h"
#include "nsReadableUtils.h"
#include "nsString.h"
#include "nsTArray.h"
#include "nsUnicharUtils.h"

// A face entry with no font behind it: StealthPublishCharacterMap reads only the
// two user-font bits of it.
class StealthProbeFontEntry final : public gfxFontEntry {
 public:
  StealthProbeFontEntry() : gfxFontEntry("probe"_ns) {}
  gfxFontEntry* Clone() const override { return nullptr; }

 protected:
  gfxFont* CreateFontInstance(const gfxFontStyle* aFontStyle) override {
    return nullptr;
  }
  FontTableCache* GetFontTableCache(bool aCreate) override { return nullptr; }
};

TEST(StealthFontListHooks, PublishCharacterMap)
{
  gfxPlatform::GetPlatform();
  RefPtr<StealthProbeFontEntry> entry = new StealthProbeFontEntry();
  // Mozilla's term (`!IsUserFont()`) publishes.
  EXPECT_TRUE(StealthPublishCharacterMap(entry, true));
  EXPECT_FALSE(StealthPublishCharacterMap(entry, false));
  // A data face publishes even where Mozilla's term says no.
  entry->mIsDataUserFont = true;
  EXPECT_TRUE(StealthPublishCharacterMap(entry, false));
  // A src:local() borrow never does.
  entry->mIsLocalUserFont = true;
  EXPECT_FALSE(StealthPublishCharacterMap(entry, false));
}

TEST(StealthFontListHooks, FontFace5)
{
  int face = 0;
  EXPECT_TRUE(StealthWithFontFace5(&face, true));
  // Negative control: nothing to apply, as Mozilla's own condition.
  EXPECT_FALSE(StealthWithFontFace5(&face, false));
  // A host without the face: the settings are not applied.
  EXPECT_FALSE(StealthWithFontFace5(static_cast<int*>(nullptr), true));
}

// Every family of the bundle carries the bad-underline mark of
// font.blacklist.underline_offset, as a family DirectWrite finds does. The mark
// moves the underline offset of the whole font group and with it the descent a
// page reads: SimSun has it, NSimSun has not.
TEST(StealthFontListHooks, ABundleFamilyOfTheBadUnderlineListIsMarked)
{
  gfxPlatform::GetPlatform();
  gfxPlatformFontList* list = gfxPlatformFontList::PlatformFontList();
  ASSERT_TRUE(list);
  mozilla::fontlist::FontList* shared = list->SharedFontList();
  ASSERT_TRUE(shared);
  nsTArray<nsCString> bad;
  gfxFontUtils::GetPrefsFontList("font.blacklist.underline_offset", bad);
  for (auto& name : bad) {
    ToLowerCase(name);
  }
  auto markOf = [shared](const nsCString& aKey) {
    mozilla::fontlist::Family* family = shared->FindFamily(aKey);
    return family && family->IsBadUnderlineFamily();
  };
  for (const auto& family : StealthBundleFontList::Get()->Families()) {
    EXPECT_EQ(bad.Contains(family.mKey), markOf(family.mKey))
        << family.mName.get();
  }
  EXPECT_TRUE(markOf("simsun"_ns));
  EXPECT_FALSE(markOf("nsimsun"_ns));
}

// A face of the bundle is a font installed on the machine, as for retail on
// Windows: not the data font of an @font-face rule, whatever bytes it is made
// from. Its variations are still found.
TEST(StealthFontListHooks, ABundleFaceIsAnInstalledFont)
{
  gfxPlatform::GetPlatform();
  gfxPlatformFontList* list = gfxPlatformFontList::PlatformFontList();
  ASSERT_TRUE(list);
  auto entryOf = [list](const nsCString& aName) -> gfxFontEntry* {
    // FindAndAddFamilies is the public lookup (and takes the lock itself);
    // FindFamily is protected.
    nsTArray<FamilyAndGeneric> families;
    if (!list->FindAndAddFamilies(
            nullptr, mozilla::StyleGenericFontFamily::None, aName, &families,
            gfxPlatformFontList::FindFamiliesFlags(0))) {
      return nullptr;
    }
    FontFamily family = families[0].mFamily;
    if (!family.mShared) {
      return nullptr;
    }
    // As the product does before it reads the faces (gfxTextRun.cpp).
    if (!family.mShared->IsInitialized() &&
        !list->InitializeFamily(family.mShared)) {
      return nullptr;
    }
    gfxFontStyle style;
    mozilla::fontlist::Face* face =
        family.mShared->FindFaceForStyle(list->SharedFontList(), style);
    return face ? list->GetOrCreateFontEntry(face, family.mShared) : nullptr;
  };

  gfxFontEntry* plain = entryOf("Consolas"_ns);
  ASSERT_TRUE(plain);
  EXPECT_FALSE(plain->IsUserFont());

  gfxFontEntry* variable = entryOf("Bahnschrift"_ns);
  ASSERT_TRUE(variable);
  EXPECT_FALSE(variable->IsUserFont());
  EXPECT_TRUE(variable->HasVariations());
}

// Retail on Windows answers an optical name by the order of the asks, in each
// process. "Sitka" is an alias over the faces of every Sitka family, and
// DirectWrite makes an entry only for the faces of the family the alias is named
// after ("Sitka Text"). The others get none, and the list keeps that answer:
// "Sitka Small" asked afterwards falls back.
TEST(StealthFontListHooks, AFamilyAliasMakesOnlyTheFacesOfItsFamily)
{
  gfxPlatform::GetPlatform();
  gfxPlatformFontList* list = gfxPlatformFontList::PlatformFontList();
  ASSERT_TRUE(list);
  mozilla::fontlist::FontList* shared = list->SharedFontList();
  ASSERT_TRUE(shared);
  // Reads the names of every face: the aliases come from the name tables.
  ASSERT_TRUE(list->InitOtherFamilyNames(false));
  auto familyOf = [list](const nsCString& aName) -> mozilla::fontlist::Family* {
    nsTArray<FamilyAndGeneric> families;
    if (!list->FindAndAddFamilies(
            nullptr, mozilla::StyleGenericFontFamily::None, aName, &families,
            gfxPlatformFontList::FindFamiliesFlags(0))) {
      return nullptr;
    }
    mozilla::fontlist::Family* family = families[0].mFamily.mShared;
    if (family && !family->IsInitialized() && !list->InitializeFamily(family)) {
      return nullptr;
    }
    return family;
  };

  mozilla::fontlist::Family* alias = familyOf("Sitka"_ns);
  ASSERT_TRUE(alias);
  mozilla::fontlist::Family* named = familyOf("Sitka Text"_ns);
  ASSERT_TRUE(named);
  auto isOfNamed = [named, shared](const mozilla::fontlist::Face* aFace) {
    mozilla::fontlist::Pointer* faces = named->Faces(shared);
    for (uint32_t i = 0; i < named->NumFaces(); ++i) {
      if (faces[i].ToPtr<mozilla::fontlist::Face>(shared) == aFace) {
        return true;
      }
    }
    return false;
  };
  gfxFontStyle regular;
  AutoTArray<mozilla::fontlist::Face*, 8> asked;
  // As a font group does: every face that matches the style equally well.
  alias->FindAllFacesForStyle(shared, regular, asked);
  uint32_t made = 0;
  uint32_t refused = 0;
  for (auto* face : asked) {
    gfxFontEntry* entry = list->GetOrCreateFontEntry(face, alias);
    EXPECT_EQ(isOfNamed(face), entry != nullptr);
    (entry ? made : refused)++;
  }
  EXPECT_EQ(1u, made);
  EXPECT_GT(refused, 0u);

  mozilla::fontlist::Family* smallFamily = familyOf("Sitka Small"_ns);
  ASSERT_TRUE(smallFamily);
  mozilla::fontlist::Face* face = smallFamily->FindFaceForStyle(shared, regular);
  ASSERT_TRUE(face);
  EXPECT_FALSE(list->GetOrCreateFontEntry(face, smallFamily));
  // Its bold face was not asked: it is made as usual.
  gfxFontStyle bold;
  bold.weight = mozilla::FontWeight::FromInt(700);
  face = smallFamily->FindFaceForStyle(shared, bold);
  ASSERT_TRUE(face);
  EXPECT_TRUE(list->GetOrCreateFontEntry(face, smallFamily));

  // A face of an optical family has one weight, as DirectWrite lists an
  // instance: 500 is answered by the 400 face, and drawn at 400.
  gfxFontStyle medium;
  medium.weight = mozilla::FontWeight::FromInt(500);
  face = named->FindFaceForStyle(shared, medium);
  ASSERT_TRUE(face);
  gfxFontEntry* entry = list->GetOrCreateFontEntry(face, named);
  ASSERT_TRUE(entry);
  EXPECT_EQ(400.0f, entry->Weight().Min().ToFloat());
  EXPECT_EQ(400.0f, entry->Weight().Max().ToFloat());
}

// IsFaceOfNamedFamily looks for the face in the family the alias is named after
// without listing that family first: no alias may be asked before it is listed,
// on a list just built and after the names are read.
TEST(StealthFontListHooks, AnAliasNamesAListedFamily)
{
  gfxPlatform::GetPlatform();
  gfxPlatformFontList* list = gfxPlatformFontList::PlatformFontList();
  ASSERT_TRUE(list);
  // A list just built: no name has been read.
  list->UpdateFontList();
  auto unlisted = [list] {
    mozilla::fontlist::FontList* shared = list->SharedFontList();
    nsCString found;
    mozilla::fontlist::Family* aliases = shared->AliasFamilies();
    for (uint32_t i = 0; i < shared->NumAliases(); ++i) {
      nsAutoCString key(aliases[i].DisplayName().AsString(shared));
      ToLowerCase(key);
      mozilla::fontlist::Family* named = shared->FindFamily(key, true);
      if (!named || !named->IsInitialized()) {
        found.Append(aliases[i].Key().AsString(shared));
        found.Append(';');
      }
    }
    return found;
  };
  EXPECT_STREQ("", unlisted().get());
  ASSERT_TRUE(list->InitOtherFamilyNames(false));
  ASSERT_GT(list->SharedFontList()->NumAliases(), 0u);
  EXPECT_STREQ("", unlisted().get());
}

TEST(StealthFontListHooks, SkipsHostCollection)
{
  int system = 0;
  int bundled = 0;
  EXPECT_TRUE(StealthSkipsHostCollection(
      nullptr, reinterpret_cast<const IDWriteFontCollection*>(&system),
      reinterpret_cast<const IDWriteFontCollection*>(&system)));
  // The bundled collection is still enumerated.
  EXPECT_FALSE(StealthSkipsHostCollection(
      nullptr, reinterpret_cast<const IDWriteFontCollection*>(&bundled),
      reinterpret_cast<const IDWriteFontCollection*>(&system)));
}

TEST(StealthFontListHooks, FaceIndex)
{
  // Mozilla's literal 0 stays 0 for every font that is not a .ttc face of the
  // bundle.
  EXPECT_EQ(StealthFaceIndex(0, 0), 0u);
  EXPECT_EQ(StealthFaceIndex(1, 0), 1u);
  EXPECT_EQ(StealthFaceIndex(7, 0), 7u);
  // An entry without a bundle index returns Mozilla's value.
  EXPECT_EQ(StealthFaceIndex(0, 5), 5u);
}

// Mozilla's own value never decides the next ones.
TEST(StealthFontListHooks, UsePrefFontList)
{
  EXPECT_TRUE(StealthUsePrefFontList(nullptr, false));
}

TEST(StealthFontListHooks, UseCmaps)
{
  EXPECT_TRUE(StealthUseCmaps(nullptr, false));
}

TEST(StealthFontListHooks, MayDeferCmapLoading)
{
  EXPECT_FALSE(StealthMayDeferCmapLoading(nullptr, true));
}

TEST(StealthFontListHooks, NoFontsFound)
{
  EXPECT_FALSE(StealthNoFontsFound(nullptr, true));
}

TEST(StealthFontListHooks, BundledFontsApply)
{
  EXPECT_FALSE(StealthBundledFontsApply(
      nullptr, reinterpret_cast<const IDWriteFontCollection*>(1)));
}

#endif  // GFX_TESTSTEALTHFONTLISTHOOKS_H
