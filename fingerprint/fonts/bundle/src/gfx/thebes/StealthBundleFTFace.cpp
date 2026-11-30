/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthBundleFTFace.h"

#include <string.h>

#include <utility>

#include "mozilla/UniquePtr.h"
#include "nsDebug.h"
#include "nsString.h"

using mozilla::MakeAndAddRef;
using mozilla::MakeUniqueFallible;
using mozilla::UniquePtr;
using mozilla::gfx::Factory;
using mozilla::gfx::SharedFTFace;

static mozilla::Atomic<int32_t> sLiveStreams{0};

StealthBundleFTStream::StealthBundleFTStream(
    StealthBundleFontList::FileBlob* aBlob)
    : mRec(), mBlob(aBlob) {
  // A memory stream, as FT_Stream_OpenMemory makes one: `read` is null and every
  // accessor of FreeType's stream code then reads `base` directly.
  mRec.base = const_cast<unsigned char*>(
      static_cast<const unsigned char*>(aBlob->Data()));
  mRec.size = aBlob->Length();
  mRec.pos = 0;
  mRec.descriptor.pointer = this;
  mRec.read = nullptr;
  mRec.close = &StealthBundleFTStream::Close;
  ++sLiveStreams;
}

StealthBundleFTStream::~StealthBundleFTStream() { --sLiveStreams; }

/* static */
void StealthBundleFTStream::Close(FT_Stream aStream) {
  // The record is the first member of the holder and is not read again by
  // FreeType after this call (the stream is external to the face).
  delete static_cast<StealthBundleFTStream*>(aStream->descriptor.pointer);
}

/* static */
int32_t StealthBundleFTStream::LiveCount() { return sLiveStreams; }

already_AddRefed<SharedFTFace> StealthCreateBundleSharedFTFace(
    StealthBundleFontList::FileBlob* aBlob, const nsACString& aPath,
    int aFaceIndex) {
  if (!aBlob || !aBlob->Length()) {
    return nullptr;
  }
  if (aPath.IsEmpty()) {
    NS_WARNING(
        "StealthCreateBundleSharedFTFace: a bundle face with no path is "
        "refused");
    return nullptr;
  }
  FT_Library library = Factory::GetFTLibrary();
  if (!library) {
    return nullptr;
  }

  // From here FreeType owns the holder: it calls Close exactly once, from
  // FT_Done_Face or from a failed FT_Open_Face, so the caller never frees it.
  auto* holder = new StealthBundleFTStream(aBlob);
  FT_Open_Args args;
  memset(&args, 0, sizeof(args));
  args.flags = FT_OPEN_STREAM;
  args.stream = &holder->mRec;

  FT_Face face = nullptr;
  // The same lock Factory::NewFTFaceFromData takes around FT_New_Memory_Face.
  Factory::LockFTLibrary(library);
  const FT_Error error = FT_Open_Face(library, &args, aFaceIndex, &face);
  Factory::UnlockFTLibrary(library);
  if (error != FT_Err_Ok || !face) {
    return nullptr;
  }

  // The charmap selection of Factory::NewSharedFTFaceFromData, done while the
  // face is still private to this function.
  if (FT_Select_Charmap(face, FT_ENCODING_UNICODE) != FT_Err_Ok &&
      FT_Select_Charmap(face, FT_ENCODING_MS_SYMBOL) != FT_Err_Ok) {
    Factory::ReleaseFTFace(face);
    return nullptr;
  }

  // The filename is the one the face is known by (CloneFace opens it); the
  // SharedFTFace owns this copy.
  const size_t length = aPath.Length() + 1;
  UniquePtr<char[]> filename = MakeUniqueFallible<char[]>(length);
  if (!filename) {
    Factory::ReleaseFTFace(face);
    return nullptr;
  }
  memcpy(filename.get(), aPath.BeginReading(), aPath.Length());
  filename[aPath.Length()] = '\0';
  return MakeAndAddRef<SharedFTFace>(face, std::move(filename), aFaceIndex);
}
