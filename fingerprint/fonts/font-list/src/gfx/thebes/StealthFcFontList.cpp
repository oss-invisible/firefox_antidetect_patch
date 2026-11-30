/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthFcFontList.h"

#include <fontconfig/fontconfig.h>
#include <harfbuzz/hb.h>

#include <utility>

#include "SharedFontList-impl.h"
#include "StealthBundleFTFace.h"
#include "StealthBundleFontList.h"
#include "gfxFcPlatformFontList.h"
#include "gfxFontUtils.h"
#include "mozilla/RefPtr.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "mozilla/gfx/2D.h"
#include "nsString.h"
#include "nsTArray.h"

using mozilla::MakeAndAddRef;
using mozilla::MakeRefPtr;
using mozilla::gfx::Factory;
using mozilla::gfx::SharedFTFace;
namespace fontlist = mozilla::fontlist;

// Global namespace on purpose: gfxFontconfigFontEntry declares
// `friend struct StealthFcAccess;` (gfxFcPlatformFontList.h) so that this file
// can reach gfxFontEntry::InitializeFrom, which is protected.
struct StealthFcAccess {
  static void InitializeFrom(gfxFontconfigFontEntry* aEntry,
                             fontlist::Face* aFace,
                             const fontlist::Family* aFamily) {
    aEntry->InitializeFrom(aFace, aFamily);
  }
};

void StealthDeclareFontFile(FcPattern* aPattern, const char* aFile,
                            int aIndex) {
  // STEALTH: put back the file that `CreatePatternForFace` has just removed.
  //
  // That function gives fontconfig a FAKE file name and then deletes FC_FILE
  // and FC_INDEX, because a font downloaded by a page has no file. Our bundle's
  // faces do have one, and hiding it costs: with no file in the pattern,
  // `CreateScaledFont` builds an `UnscaledFont` without a path,
  // `GetFontDescriptor` fails and Gecko sends the font BYTES to WebRender
  // instead of the path. Measured 65.9 MB in the parent process against 1.9 on
  // an empty page - known bug B154.
  //
  // A caller that passes no file sees no difference: the branch does not run.
  if (aFile && *aFile) {
    FcPatternAddString(aPattern, FC_FILE,
                       reinterpret_cast<const FcChar8*>(aFile));
    FcPatternAddInteger(aPattern, FC_INDEX, aIndex);
  }
}

bool StealthDropPatternWithoutFamily(
    const RefPtr<gfxFontconfigFontFamily>& aFamily) {
  // Bundle-only: drop every pattern that arrives while aFontFamily is still
  // null (see the comment of the header: AddPatternToFontList).
  return !aFamily;
}

bool StealthSkipsSystemFontSetCore(bool aBundleOnly) { return aBundleOnly; }

bool StealthSkipsSystemFontSet(const gfxPlatformFontList* aList) {
  return StealthSkipsSystemFontSetCore(aList->StealthBundleOnly());
}

void StealthDeclareTextOptions(FcPattern* aPattern) {
  // STEALTH: the declaration goes into the PATTERN, not into the readers.
  //
  // There are TWO readers of these values, and fixing one leaves the other on
  // the machine: `PrepareFontOptions` (which the caller, CreateFontInstance,
  // calls right after this function) builds the FreeType load flags, and
  // `ScaledFontFontconfig::InstanceData` (gfx/2d, lines 140-185) reads the SAME
  // pattern again to build the options that go to WebRender, which is the path
  // that really rasterizes. With only the first one fixed, the measurement did
  // not move by a bit: this is the one-place rule seen live, the same fact
  // computed in two places.
  //
  // Writing it into the pattern makes the deciding place one again, and the
  // two readers stay the upstream code they were.
  //
  // The pattern they work on has already been through, as the upstream comment
  // in `PrepareFontOptions` says, "user and system fontconfig configurations":
  // so `/etc/fonts` decided how we rasterize the faces that WE ship.
  // Measured on 2026-08-16 through the product, same binary and same page:
  // pixel hash 3842037683 with the host's fontconfig (which on this machine
  // is `hintslight`), 1512591551 with an empty configuration, 2489286717 with
  // `hintnone`. A page reads those bytes with `getImageData`.
  //
  // These are TWO and not six: `FC_RGBA`, `FC_LCD_FILTER` and
  // `FC_EMBEDDED_BITMAP` measure identical in every configuration tried, and
  // stay where they are.
  //
  // No fallback if the declaration is missing: that would mean asking the
  // machine again, and `StealthDeclarationGate` refuses to start before
  // getting here.
  const int32_t hintstyle =
      mozilla::StaticPrefs::zoom_stealth_text_freetype_hintstyle();
  if (hintstyle >= 0) {
    FcPatternDel(aPattern, FC_HINT_STYLE);
    FcPatternDel(aPattern, FC_HINTING);
    FcPatternAddInteger(aPattern, FC_HINT_STYLE, hintstyle);
    FcPatternAddBool(aPattern, FC_HINTING,
                     hintstyle == FC_HINT_NONE ? FcFalse : FcTrue);
  }
  const int32_t antialias =
      mozilla::StaticPrefs::zoom_stealth_text_freetype_antialias();
  if (antialias >= 0) {
    FcPatternDel(aPattern, FC_ANTIALIAS);
    FcPatternAddBool(aPattern, FC_ANTIALIAS, antialias ? FcTrue : FcFalse);
  }
}

bool StealthPopulateSharedList(gfxFcPlatformFontList* aList) {
  return aList->StealthBundleOnly() &&
         StealthPopulateSharedList(aList->SharedFontList());
}

bool StealthPopulateSharedList(fontlist::FontList* aList) {
  // Uniform bundle: build the shared family list + faces from our manifest,
  // skipping the fontconfig enumeration (host fonts never enter). Linux builds
  // faces eagerly, so AddFaces each family here.
  auto* bundle = StealthBundleFontList::Get();  // never null; it crashes first
  if (!aList) {
    return false;
  }
  nsTArray<fontlist::Family::InitData> famData(bundle->Families().Clone());
  aList->SetFamilyNames(famData);
  for (uint32_t i = 0; i < aList->NumFamilies(); i++) {
    auto& fam = aList->Families()[i];
    nsTArray<fontlist::Face::InitData> faceData;
    bundle->GetFaces(fam.DisplayName().AsString(aList), faceData);
    fam.AddFaces(aList, faceData);
  }
  return true;
}

already_AddRefed<gfxFontEntry> StealthCreateBundleFontEntry(
    gfxFcPlatformFontList* aList, fontlist::Face* aFace,
    const fontlist::Family* aFamily) {
  return StealthCreateBundleFontEntry(aFace, aFamily, aList->SharedFontList());
}

already_AddRefed<gfxFontEntry> StealthCreateBundleFontEntry(
    fontlist::Face* aFace, const fontlist::Family* aFamily,
    fontlist::FontList* aList) {
  // Instantiate the face straight from its bundle file via FreeType, over the
  // bytes of the ONE mapping of that file.
  const nsCString file(aFace->mDescriptor.AsString(aList));
  // Stealth: ONE mapping per FILE, shared by every face - the same thing
  // Windows does, with the same blob and the same lifetime.
  //
  // How we got here, in steps. First FreeType received a `malloc` copy of the
  // whole file PER FACE, invisible to about:memory: measured 2026-08-14 on a
  // page that touches 1, 10, 34 and 68 families, the unclassified heap of the
  // content process was 0.6, 9.0, 98.7 and 319.9 MB, that is ~1.7 times the
  // bytes of the files touched - which is the faces/families ratio (129/68).
  // Then the bytes were lent through a flag and a constructor added to
  // Mozilla's FontData. Now they are lent through types of ours
  // (StealthBundleFTFace.h): the face is opened over the mapping with a stream
  // that holds the blob, so the bytes live as long as the face does, and
  // FontData is the tag's again.
  //
  // The face has a PATH and no FontData, so Mozilla's own file branches run
  // for it: CloneFace opens the path, CreateFontInstance reads FC_FILE and
  // FC_INDEX from the pattern, the table reads go through FreeType and
  // HarfBuzz by face index. A face with no path is REFUSED here: nothing
  // downstream could describe it, and WebRender would be sent its bytes.
  auto* bundle = StealthBundleFontList::Get();
  RefPtr<StealthBundleFontList::FileBlob> blob = bundle->GetFaceBlob(file);
  if (!blob || !blob->Length()) {
    return nullptr;
  }
  nsAutoCString facePath;
  if (!StealthBundleFontList::GetFacePath(file, facePath) ||
      facePath.IsEmpty()) {
    NS_WARNING(
        "StealthCreateBundleFontEntry: the bundle file has no path; no entry "
        "is made for it");
    return nullptr;
  }
  RefPtr<SharedFTFace> face =
      StealthCreateBundleSharedFTFace(blob, facePath, aFace->mIndex);
  if (!face) {
    return nullptr;
  }
  nsAutoCString name(aFamily->DisplayName().AsString(aList));
  RefPtr fe = MakeRefPtr<gfxFontconfigFontEntry>(
      name, aFace->mWeight, aFace->mWidth, aFace->mStyle, std::move(face));
  // The data-font constructor builds its pattern with CreatePatternForFace,
  // which drops the file; it is declared again here, on the entry's own
  // pattern, before anything reads it.
  StealthDeclareFontFile(fe->GetPattern(), facePath.get(), aFace->mIndex);
  // Wire the entry back to its shared-list face, exactly as the non-stealth
  // path of CreateFontEntry does and as the CoreText bundle-only branch
  // (CoreTextFontList.cpp, CreateFontEntry) does. This branch omitted it -
  // found 2026-08-07 - which left mShmemFace null for EVERY bundled face on
  // Linux.
  //
  // The DWrite branch was named here too, citing gfxDWriteFontList.cpp:1211.
  // That was WRONG: 1211 is in the host-collection branch, and the bundle-only
  // branch (gfxDWriteFontList::CreateStealthBundleFontEntry, now in
  // StealthDWriteFontList.cpp) omitted the call just like this one did, until
  // 2026-08-08. So this comment asserted a symmetry that did not exist and
  // would have kept anyone from looking - which is the whole reason a
  // cross-reference in a comment has to be checked against the code it
  // names, not trusted.
  // Two consequences: gfxFont::SanitizeMetrics could not tell a bundled face
  // from any other font, so the manifest's vertical metrics were silently
  // never applied; and the entry's charmap could never be published back
  // into the shared list (the mShmemFace->SetCharacterMap path), leaving
  // families permanently not-fully-initialized, which is what lets the async
  // cmap path record a codepoint in mCodepointsWithNoFonts and keep that
  // verdict for the rest of the session.
  //
  // Setting mShmemFace here was necessary for that second consequence and NOT
  // sufficient: ReadCMAP still refused to publish, because it asked
  // `!IsUserFont()` and every bundled face is built from file data. That half
  // is fixed separately, in gfxFontEntry::ShouldPublishCharacterMap.
  StealthFcAccess::InitializeFrom(fe.get(), aFace, aFamily);
  return fe.forget();
}
