# fingerprint/fonts/synthetic-bold

Category: spoof
Prefs: none
Test: gtest TestStealthSyntheticBold.cpp (StealthSyntheticBoldRule.*, StealthSyntheticBoldFont.*, Linux)

## What it does

On Linux, synthetic bold (a family asked bold that has no bold face) is decided and drawn as Windows retail Firefox does it with DirectWrite: the same condition for applying it, the same multistrike of the glyph and the same added advance, so canvas pixels and text widths of a page do not differ between hosts.

## Hooks in Mozilla files

Every hook line carries `// STEALTH-HOOK(fingerprint/fonts/synthetic-bold)`: `gfx/2d/ScaledFontFontconfig.cpp` (the multi-strike bit of the instance data and the WebRender synthetic-bold flag), `gfx/thebes/gfxFT2FontBase.cpp` (the added advance), `gfx/thebes/gfxFcPlatformFontList.cpp` (the decision for a face), `gfx/2d/moz.build` and `gfx/thebes/moz.build` (our files).

## Our own files

`gfx/2d/StealthMultistrikeBold.h`, `gfx/thebes/StealthSyntheticBold.cpp`, `gfx/thebes/StealthSyntheticBold.h`, `gfx/thebes/StealthSyntheticBold.mozbuild`, `gfx/tests/gtest/TestStealthSyntheticBold.cpp`
