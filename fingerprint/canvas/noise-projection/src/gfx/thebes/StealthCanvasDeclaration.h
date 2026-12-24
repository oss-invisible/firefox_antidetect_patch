/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef GFX_STEALTHCANVASDECLARATION_H
#define GFX_STEALTHCANVASDECLARATION_H

#include "StealthEngineActive.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "mozilla/gfx/StealthCanvasProjection.h"

namespace mozilla {
namespace gfx {

/**
 * The canvas noise as the core declared it: the seed, or 0 when the
 * canvas is to be left exactly as drawn (the engine is off, or the canvas noise
 * is declared off, zoom.stealth.canvas.substitute_pixels), and the tolerance
 * that tells a blend of two colours from a neighbourhood with a third
 * (zoom.stealth.canvas.edge_tolerance, 0-255, refused at launch when missing). Every place that applies gfx::StealthProjectPixels
 * asks here, so the rule is written once.
 */
inline gfx::StealthCanvasNoise StealthCanvasNoiseDeclared() {
  if (!StealthEngineActive() ||
      !StaticPrefs::zoom_stealth_canvas_substitute_pixels()) {
    return gfx::StealthCanvasNoise::Off();
  }
  return {StaticPrefs::zoom_stealth_fpp_hw_seed(),
          StaticPrefs::zoom_stealth_canvas_edge_tolerance()};
}

}  // namespace gfx
}  // namespace mozilla

#endif  // GFX_STEALTHCANVASDECLARATION_H
