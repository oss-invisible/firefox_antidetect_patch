/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// StealthHBFace (gfx/thebes/StealthHBFace.h) is the guard against a dangling
// hb_face_t*: a NAMED face converts to the pointer, a temporary does not
// compile (the use-after-free of the design font was exactly that
// conversion). Built on every platform, because StealthDesignMetrics runs on
// both. The suite is StealthBundleHooks, already in the default gtest filter and
// not tied to one platform; the runtime case uses the bundled font as a data
// font, which both platforms' font lists can make.

#include "gtest/gtest.h"

#include <type_traits>

#include "StealthHBFace.h"
#include "TestStealthBundledConsolas.h"
#include "gfxPlatform.h"
#include "harfbuzz/hb.h"

static_assert(!std::is_convertible_v<StealthHBFace&&, hb_face_t*>,
              "a temporary StealthHBFace must not convert to hb_face_t*");
static_assert(std::is_convertible_v<const StealthHBFace&, hb_face_t*>,
              "a named StealthHBFace converts to hb_face_t*");
static_assert(!std::is_copy_constructible_v<StealthHBFace> &&
                  !std::is_move_constructible_v<StealthHBFace>,
              "StealthHBFace is neither copied nor moved");

// A named StealthHBFace built from a real font entry gives a live face: not
// null, with glyphs, and hb_font_create on it works.
TEST(StealthBundleHooks, HBFaceNamedWrapperConvertsToALiveFace)
{
  // The platform and its font list.
  gfxPlatform::GetPlatform();
  nsCString tried;
  RefPtr<FontData> data = StealthLoadBundledConsolas(tried);
  ASSERT_TRUE(data) << "the bundled consola7_00.ttf could not be read; looked"
                    << " at:" << tried.get();
  RefPtr<gfxFontEntry> entry = StealthMakeConsolasEntry(data);
  ASSERT_TRUE(entry);

  const auto face(StealthGetHBFace(entry));
  hb_face_t* hbFace = face;
  ASSERT_NE(nullptr, hbFace);
  EXPECT_GT(hb_face_get_glyph_count(hbFace), 0u);
  hb_font_t* hbFont = hb_font_create(hbFace);
  ASSERT_TRUE(hbFont);
  hb_font_destroy(hbFont);
}
