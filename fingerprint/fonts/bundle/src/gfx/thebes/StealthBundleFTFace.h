/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef GFX_STEALTHBUNDLEFTFACE_H
#define GFX_STEALTHBUNDLEFTFACE_H

// The bundle's font files, handed to FreeType on types of OURS (Linux).
//
// The bundle's bytes are the mapping of the file
// (StealthBundleFontList::FileBlob), one per file, shared by every face. A face
// is opened over them with FT_Open_Face and a stream whose record points into
// the mapping and whose `close` releases the holder below: FreeType calls it
// exactly once, from FT_Done_Face (or from a failed FT_Open_Face), so the bytes
// live exactly as long as the face does, whatever happens to the cache and to
// the caller's own reference. FontData (Mozilla's refcounted buffer) is not
// involved: it stays the tag's.
//
// One entry for the rest of the engine, StealthCreateBundleSharedFTFace: the
// blob is borrowed (the stream takes its own reference), the result is owned
// (already_AddRefed).

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYSTEM_H

#include <stdint.h>

#include "StealthBundleFontList.h"
#include "mozilla/AlreadyAddRefed.h"
#include "mozilla/Atomics.h"
#include "mozilla/RefPtr.h"
#include "mozilla/gfx/2D.h"
#include "nsStringFwd.h"

// The holder FreeType keeps for the life of one face. Allocated with `new` by
// StealthCreateBundleSharedFTFace; deleted by Close, which FreeType calls.
struct StealthBundleFTStream {
  explicit StealthBundleFTStream(StealthBundleFontList::FileBlob* aBlob);
  ~StealthBundleFTStream();
  StealthBundleFTStream(const StealthBundleFTStream&) = delete;
  StealthBundleFTStream& operator=(const StealthBundleFTStream&) = delete;

  // FT_StreamRec::close. Deletes the holder, which releases the blob. Nothing
  // reads the record afterwards: the stream is external to the face.
  static void Close(FT_Stream aStream);

  // Holders alive now. For the gtests only.
  static int32_t LiveCount();

  FT_StreamRec mRec;
  RefPtr<StealthBundleFontList::FileBlob> mBlob;
};

// The SharedFTFace of face aFaceIndex of the bundle file aBlob, which is at
// aPath. The face reads from the mapping (memory stream); GetFontData() is null
// and GetFilename() is aPath, so Mozilla's own code takes the by-file branches
// (CloneFace opens the path, CreateFontInstance reads FC_FILE). The charmap is
// Unicode, else MS symbol, as Factory::NewSharedFTFaceFromData selects it.
//
// aBlob is borrowed; the result is owned. Null when aBlob is null or empty,
// when aPath is empty (a face with no path is refused: nothing downstream can
// describe it), when FreeType cannot open the face or when it has no usable
// charmap. In every failure the holder has been released.
already_AddRefed<mozilla::gfx::SharedFTFace> StealthCreateBundleSharedFTFace(
    StealthBundleFontList::FileBlob* aBlob, const nsACString& aPath,
    int aFaceIndex);

#endif  // GFX_STEALTHBUNDLEFTFACE_H
