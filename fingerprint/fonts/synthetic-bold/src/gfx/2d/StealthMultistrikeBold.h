/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef MOZILLA_GFX_STEALTHMULTISTRIKEBOLD_H_
#define MOZILLA_GFX_STEALTHMULTISTRIKEBOLD_H_

// Linux only (fontconfig). The one property that carries "this font instance
// is made bold by Gecko's own multi-strike, not by the rasteriser" from the
// place that decides it (gfx/thebes/StealthSyntheticBold.h, which writes it
// into the render pattern in place of FC_EMBOLDEN) to its two readers: the
// gfxFontconfigFont constructor (gfxFont::mApplySyntheticBold) and
// ScaledFontFontconfig::InstanceData (which then has no EMBOLDEN, so
// FreeType's embolden is not applied to the same face).

#include <fontconfig/fontconfig.h>

#include <cstdint>

namespace mozilla::gfx {

constexpr char kStealthMultistrikeBoldProperty[] = "stealth.multistrike_bold";

inline bool StealthPatternMultistrikeBold(FcPattern* aPattern) {
  FcBool multistrike = FcFalse;
  return aPattern &&
         FcPatternGetBool(aPattern, kStealthMultistrikeBoldProperty, 0,
                          &multistrike) == FcResultMatch &&
         multistrike;
}

// The bit of ScaledFontFontconfig::InstanceData::mFlags that says the same,
// above the bits of Mozilla's own enum.
constexpr uint8_t kStealthMultistrikeBoldFlag = 1 << 6;

inline uint8_t StealthMultistrikeBoldFlags(FcPattern* aPattern,
                                           uint8_t aFlags) {
  return StealthPatternMultistrikeBold(aPattern)
             ? uint8_t(aFlags | kStealthMultistrikeBoldFlag)
             : aFlags;
}

// WebRender has no multi-strike on FreeType: it is told to embolden.
template <typename Flags>
inline void StealthAddMultistrikeBold(uint8_t aInstanceFlags, Flags aSynthetic,
                                      Flags* aOptionsFlags) {
  if (aInstanceFlags & kStealthMultistrikeBoldFlag) {
    *aOptionsFlags |= aSynthetic;
  }
}

inline bool StealthMultistrikeBoldApplied(FcPattern* aPattern, bool aApplied) {
  return StealthPatternMultistrikeBold(aPattern) || aApplied;
}

}  // namespace mozilla::gfx

#endif  // MOZILLA_GFX_STEALTHMULTISTRIKEBOLD_H_
