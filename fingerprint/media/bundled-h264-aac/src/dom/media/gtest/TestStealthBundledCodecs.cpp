/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "FFVPXRuntimeLinker.h"
#include "PlatformDecoderModule.h"
#include "gtest/gtest.h"
#include "nsString.h"

#if defined(__linux__) && !defined(__ANDROID__) && defined(__x86_64__)

namespace mozilla {

// The bundled libavcodec decodes H.264 and AAC, as the Windows system decoders
// do: without the piece the two answers are empty.
TEST(StealthBundledCodecs, FfvpxDecodesH264AndAac)
{
  ASSERT_TRUE(FFVPXRuntimeLinker::Init());
  RefPtr<PlatformDecoderModule> ffvpx = FFVPXRuntimeLinker::CreateDecoder();
  ASSERT_TRUE(ffvpx);
  for (const char* mime : {"video/avc", "audio/mp4a-latm"}) {
    EXPECT_FALSE(
        ffvpx->SupportsMimeType(nsDependentCString(mime), nullptr).isEmpty())
        << mime;
  }
}

}  // namespace mozilla

#endif  // Linux x86_64
