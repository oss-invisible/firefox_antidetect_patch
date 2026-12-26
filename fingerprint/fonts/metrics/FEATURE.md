# fingerprint/fonts/metrics

Category: spoof
Prefs: zoom.stealth.text.system_quality, zoom.stealth.text.coverage_ladder, gfx.font_rendering.cleartype_params.rendering_mode (read through an atomic mirror, StealthTextMeasuring.h)
Test: gtest StealthFontMetrics.* (gfx/tests/gtest/TestStealthFontMetrics.cpp, Linux: the average character width is DirectWrite's, also off the main thread; advance and ink box from the design of the face; drawn glyph coverage on the declared ladder; vertical metrics, underline, strikeout and widest advance of a data font; the underline and strikeout of a bundled face and of a web font at the unrounded size; the manifest lines against the tables of every bundled face; the design font of a shaper dies with the shaper, StealthDesignFont.* in gfx/tests/gtest/TestStealthHBFace.cpp), StealthGlyphCoverage.A8MaskIsOnTheLadder, StealthTextQuality.* (gfx/tests/gtest/TestStealthTextQuality.cpp, Windows: declared text quality, no call to the host's DirectWrite); wrapper:tests/test_canvas_measure_text_metrics_e2e.py::test_measure_text_vertical_metrics_are_whole_and_retail (vertical metrics a page reads)

## What it does

Declares the metrics and the drawing of text the way Windows has them, so that no value a page reads comes from the host:
- the Windows text quality (zoom.stealth.text.system_quality: 0, 4 or 5, anything else refuses) and the ClearType parameters are declared, DirectWrite's own defaults are never asked (gfxDWriteFonts.cpp);
- on the FreeType backend the glyph advance, the ink box and the average character width are the design values of the face read through HarfBuzz (never FreeType's hinted ones) scaled by the unrounded size, as gfxDWriteFont does; on Windows the advances and metrics are the system DirectWrite's, and HarfBuzz design advances are used only with FreeType (Linux);
- the vertical metrics, the underline, the strikeout and the widest advance of every FreeType font are DirectWrite's, from the OS/2, hhea and post tables at the unrounded size, for bundled faces and web fonts alike (StealthDWriteVerticalMetrics);
- the coverage of an A8 glyph mask is snapped to the declared ladder before any mask filter.

## Hooks in Mozilla files

All hooks are one line with the marker `// STEALTH-HOOK(fingerprint/fonts/metrics)` and no other comment; the explanations below live here, not in the Mozilla files.

- `gfx/skia/skia/src/core/SkScalerContext.cpp`: `#include "mozilla/gfx/StealthGlyphCoverage.h"` in a block after Skia's includes (registration), and `mozilla::gfx::StealthQuantiseGlyphCoverage(*unfilteredGlyph);` in SkScalerContext::getImage (anchor: right after the `if (!fGenerateImageFromPath) {...} else {...}` block that fills the mask, before `if (fMaskFilter)`). The call sits before the mask filter on purpose: a blur must act on the already quantised mask, and after getImage the output mask is already blurred, so neither a guard at the top nor a wrap of the function fits; the mask is born in three places (DirectWrite, FreeType, from a path), so a wrap of an expression does not fit either. The function takes the glyph and does the kA8 check itself (a colour glyph is kARGB32 and never reaches it); it reads the image through SkGlyph::mask(). The header declares `class SkGlyph;` and nothing else of Skia. This file is in the vendored Skia tree, so every Skia update can conflict with the block.
- `gfx/thebes/gfxDWriteFonts.cpp` (Windows):
  - `#include "StealthTextQuality.h"` in a block of ours after Mozilla's includes (registration);
  - `if (StealthTextQualityDeclared()) return StealthDeclaredTextQuality();` at the top of GetSystemTextQuality (guard with a value, G15): with the engine on the declared quality is returned (only 0, 4 or 5; anything else calls StealthRefuse) and SystemParametersInfo is never asked;
  - the receiver of `CreateRenderingParams` in gfxDWriteFont::UpdateClearTypeVars is `StealthDWriteFactory(Factory::GetDWriteFactory())` (wrap-expression, the second line of Mozilla's call is unchanged): with the engine on the proxy answers E_FAIL without calling DWrite, so the caller goes down its own failed-factory road with the declared values; with the engine off it forwards to the real factory. The receiver is wrapped, not the result, because the host is read by the call itself;
  - the condition of the ClearType prefs block is `StealthClearTypeParamsApply(<Mozilla's condition>)`: true with the engine on whatever the declared quality, otherwise Mozilla's own condition. The six hard-coded defaults of UpdateClearTypeVars remain as the stock Firefox baseline; with the engine on every one of them is declared.
  GDI gamma (GetSystemGDIGamma) is still read from the host, on purpose: it only feeds the GDI-classic rendering settings, and canvas text never takes that road (allowForceGDIClassic is false for every font it uses), so no page can read a pixel it shapes.
- `gfx/thebes/gfxFT2FontBase.cpp` (Linux and Android; the glyph extents come from HarfBuzz design-space values, never from FreeType's hinted ones, engine rule 7):
  - `#include "StealthDesignMetrics.h"` in a block of ours (registration);
  - `StealthDWriteAveCharWidth(*this, mMetrics);` in InitExtraMetrics (anchor: after the `if (aveCharWidth == 0.0)` block; it replaces the value Mozilla then uses at once for maxAdvance; a guard at the top would be overwritten by Mozilla's later writes, and the value is born in several writes; `mMetrics` is the protected field it changes, passed as argument);
  - `const StealthDesignAdvance design(*this, aGID, aAdvance);` as the first statement of GetFTGlyphExtents (scope: it reads the shaper, the unitsPerEm and the design advance BEFORE the function locks the FreeType face, see "Lock order");
  - `StealthDesignAdvanceWrite(design, bold.x, aAdvance);` in GetFTGlyphExtents (anchor: after Mozilla's `if (aAdvance) {...}` block, before `if (aBounds)`; it overwrites *aAdvance with the design advance times the unrounded size plus the synthetic-bold strength, and takes no lock; Mozilla's block is pure arithmetic on the loaded glyph slot, so the final value is the same as when it was skipped; it needs `bold.x`, a local born after the glyph is loaded and from a private member function, so a guard at the top and a wrap of the function do not reach it; the COLR fallback below reads the overwritten *aAdvance). One hook that writes in its destructor would need a second face lock for the strength and would write even when the glyph fails to load;
  - `if (StealthDesignGlyphBounds(*this, aGID, aBounds)) return true;` at the top of GetGlyphBounds (guard);
  - `StealthDWriteVerticalMetrics(*this, mMetrics);` in InitExtraMetrics (anchor: after the emAscent/emDescent block, the last statement, when Mozilla's own values are final; gfxFont::InitMetrics runs SanitizeMetrics after it). It writes the underline and the strikeout as gfxDWriteFont does (scaled, not rounded), and SanitizeMetrics then clamps them; FreeType scales them at a whole ppem for a face that asks for it and snaps the strikeout to pixels.
  Why: Courier New is 1229 units on a 2048 em and at a requested 13.383333 px Windows reports 8.0313 px per glyph while FreeType would give 7.8022 (1229 * 13 / 2048, the right arithmetic on the wrong ppem); the design path has no FreeType fallback; Consolas at 13 px and DPR 1.5 has an average character width of 10.7212 on Windows against 11 on Linux (a default textarea 143 px against 146.667 px wide).
- `gfx/thebes/gfxFont.cpp`: `#include "StealthTextMeasuring.h"` in a block of ours (registration); `StealthTextMeasuringInit();` as the first statement of gfxFontCache::Init (notice: registers the any-thread mirror of the declared rendering mode, main thread).
- `gfx/thebes/gfxHarfBuzzShaper.h`: `#include "StealthDesignFontAccess.h"` in a block of ours after Mozilla's includes (registration: the member's type must be complete in the header), `friend struct StealthDesignFontAccess;` after the destructor and `mutable StealthDesignFont mDesignFont;` after mHBFont (members). `StealthDesignFont` (StealthDesignFontAccess.h) is a RAII type of ours: it owns exactly one reference of one hb_font_t, destroys it in its destructor, is not copyable, has no conversion to the raw pointer, only `Get()` (a borrowed pointer used inside one function) and `Publish()` (makes the font immutable and publishes it once with compareExchange; a thread that loses destroys its own). The font dies with the shaper's members, after the body of Mozilla's destructor; nothing there depends on the order, because the design font holds its own face reference and no callbacks. `StealthDesignFontAccess` (defined in StealthDesignMetrics.cpp) builds a second hb_font on the same face, used only for design-space metrics and never for shaping: scale = unitsPerEm, hb_ot_font_set_funcs pinned (HB_FONT_FUNCS from the environment must not redirect to a host rasteriser), variations applied. The shaper is shared through gfxFontCache; no lock of it is taken (see "Lock order"). The face is bound through a named AutoHBFace: an unnamed binding would be a dangling pointer (content-process crashes, feature hb-face-lifetime).
- `gfx/thebes/gfxHarfBuzzShaper.cpp` is the tag's: no hook, because the member releases its font by itself.

## Lock order

Mozilla's order in this zone, outermost first. A line of ours never takes a lock while it holds one that stands below it.

1. `gfxHarfBuzzShaper::mMutex` (held around the whole shaping of a run);
2. `gfxFont::mLock` (cached glyph metrics, taken from ShapeText under mMutex);
3. `gfxFontEntry::mLock` (UnitsPerEm, GetHarfBuzzShaper's tables, gfxFT2FontEntryBase::GetGlyph under it in write mode);
4. the FreeType face (LockFTFace, gfxFT2LockedFace; not recursive).

Why each hook respects it:

- StealthDesignAdvance takes 3 (and only the font of the shaper, published without a lock) before the face exists; StealthDesignAdvanceWrite runs with the face held and takes nothing.
- StealthDesignFontAccess::GetFont takes no mMutex: it runs under gfxFont::mLock too.
- StealthDWriteXAndCapUnits unlocks the face before it asks for the shaper; StealthDWriteVerticalMetrics reads only FT_Get_Sfnt_Table with the face held (UnitsPerEm before the lock).
- StealthDWriteCharAdvance goes through shaper->GetNominalGlyph: 1, 3, 4, in order; it and the other hooks of InitExtraMetrics run after UnlockFTFace.
- StealthDesignGlyphBounds runs with no face.
- Mozilla's own HasFontTable(SVG, COLR) under the face in GetFTGlyphExtents reads the face table with fontconfig and takes no mLock.

`build/stealth_check_sources.py` refuses a call that takes 3 (UnitsPerEm, GetHarfBuzzShaper, HasFontTable) while a file of ours holds the face. It does not see a face locked by Mozilla around a hook: that is for the reader of this section and the gtests StealthFontMetrics.AnAdvanceTakesTheEntryLockBeforeTheFace and StealthFontMetrics.AnAdvanceDoesNotTakeTheShaperMutex.

## Copies of Mozilla's code

StealthDesignMetrics.h copies gfxDWriteFont::MeasureGlyphWidth (glyph-advance-design), GetGlyphBounds, and, from ComputeMetrics, the choice of subpixel positions (designmetrics-subpixel), the average character width (designmetrics-avecharwidth), the metrics from the ascent to the external leading (designmetrics-vmetrics) and the underline and strikeout (designmetrics-lines). Each copy has its STEALTH-MIRROR marker and its row in tools/mirror-ledger.json.

## Limits

- Not determined: on the FreeType backend a face whose table gives no thickness (post underlineThickness or OS/2 yStrikeoutSize of 0) keeps FreeType's line. `marlett.ttf` of the bundle is such a face (its post and OS/2 tables give 0 for the position and the thickness of both lines), and a web font can be one. What DirectWrite reports there has not been read. Question for a REA of dwrite.dll: for a face with post underlineThickness = 0 or OS/2 yStrikeoutSize = 0, what does `IDWriteFontFace::GetMetrics` put in `underlinePosition`, `underlineThickness`, `strikethroughPosition` and `strikethroughThickness` of `DWRITE_FONT_METRICS`: the zeros of the table, a value made from other fields (which fields, which formula), or something else?
- The engine does not read the metric columns of the bundle manifest (upem to strikeoutSize): tests of the wrapper and the core read them, and StealthFontMetrics.ManifestVerticalMetricsAreTheFaceTables keeps them equal to the tables of every bundled face.

## Our own files

- `gfx/2d/StealthGlyphCoverage.cpp`, `gfx/2d/StealthGlyphCoverage.h` (the quantiser and its SkGlyph overload)
- `gfx/thebes/StealthDesignMetrics.cpp`, `gfx/thebes/StealthDesignMetrics.h`, `gfx/thebes/StealthDesignMetrics.mozbuild`
- `gfx/thebes/StealthDesignFontAccess.h` (the friend struct and StealthDesignFont)
- `gfx/thebes/StealthTextMeasuring.h`
- `gfx/thebes/StealthTextQuality.h` (declared quality, the factory proxy, the condition of the prefs block)
- `gfx/tests/gtest/TestStealthFontMetrics.cpp`, `gfx/tests/gtest/TestStealthHBFace.cpp`, `gfx/tests/gtest/TestStealthTextQuality.cpp`

## Shape

chosen: hooks=21 files=8 removed=2 conflicts=0; a subclass of gfxFontconfigFont of ours, made in CreateFontInstance: hooks=19 files=9 removed=4 conflicts=0; why the metrics are computed by InitExtraMetrics through calls a subclass cannot override, so our class would need its own copy of Mozilla's platform metrics.

The other shape would not touch gfxFT2FontBase.cpp: it would remove `final` from gfxFontconfigFont (gfxFcPlatformFontList.h), construct our class where gfxFontconfigFontEntry::CreateFontInstance constructs Mozilla's (gfxFcPlatformFontList.cpp) and override GetGlyphWidth and GetGlyphBounds there.
gfxFT2FontBase::InitExtraMetrics is not virtual and reads the space and zero advances with GetCharExtents (which calls GetFTGlyphExtents directly, FreeType's hinted values): to give the same values our class would repeat the 300 lines of InitMetricsFromPlatform and InitExtraMetrics and follow each of their changes, against six hooks in the file that owns the values.
