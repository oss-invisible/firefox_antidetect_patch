# fingerprint/canvas/text-metrics

Category: spoof
Prefs: none
Test: wrapper `tests/test_canvas_measure_text_metrics_e2e.py::test_measure_text_vertical_metrics_are_whole_and_retail`, `tests/test_canvas_create_pattern_projection_e2e.py::test_create_pattern_from_a_webgl_canvas_carries_the_projection`, `tests/test_canvas_create_pattern_projection_e2e.py::test_create_pattern_from_an_offscreen_webgl_canvas_carries_the_projection`, gtest `StealthCanvasPageSnapshot.TheSnapshotOfTheContextIsNotTakenWhenItHasAnElement` (counts the calls: the element's snapshot is taken, never the context's own; the context without an element is the control); measureText additivity (the sum of the parts equals the whole)

## What it does

`measureText` runs Mozilla's code with no hook of ours. Its vertical metrics come from `gfxFont`'s metrics, which for a bundled face carry the values of the font manifest on every backend (`fingerprint/fonts/metrics`), so they are the same on every host.

`createPattern` of a canvas source reads the snapshot through the element (`HTMLCanvasElement::GetSurfaceSnapshot`, `OffscreenCanvas::GetSurfaceSnapshot`), reached by `nsICanvasRenderingContextInternal::StealthGetSurfaceSnapshot()` on the source context, instead of the context's own `GetSurfaceSnapshot`: that is where `fingerprint/canvas/noise-projection` projects the declared noise on WebGL and WebGPU canvases (a 2D canvas comes back as drawn). Called on the context, a pattern made from a WebGL canvas would carry the raw pixels, and the context's own snapshot is never taken when the context has an element (a WebGL canvas would be read back for nothing). For a 2D context without a draw target the element path (`GetOptimizedSnapshot(nullptr, ...)`) and the context's `GetSurfaceSnapshot` give the same surface.

There is no jitter on the advance of a run: a real Firefox is additive (a string measured in pieces gives the sum of the whole to within seven hundred-thousandths of a pixel), and two Windows machines with the same fonts measure a string identically.

## Hooks in Mozilla files

- Two wrap-calls in `CanvasRenderingContext2D::CreatePattern` (HTMLCanvasElement and OffscreenCanvas branches): Mozilla's `RefPtr<SourceSurface> srcSurf = srcCanvas->GetSurfaceSnapshot();` becomes `RefPtr<SourceSurface> srcSurf = srcCanvas->StealthGetSurfaceSnapshot();`, the called name replaced, the line otherwise Mozilla's, no local passed. They belong to the noise projection.
- `dom/canvas/nsICanvasRenderingContextInternal.h`: one member line after Mozilla's `GetSurfaceSnapshot`, `already_AddRefed<mozilla::gfx::SourceSurface> StealthGetSurfaceSnapshot();`. It is defined in `StealthOffscreenSnapshot.cpp` of fingerprint/canvas/noise-projection: it finds its element itself (the canvas element or the OffscreenCanvas the context belongs to) and returns that element's snapshot, where the noise is applied; only a context with neither answers with its own snapshot.
- `dom/canvas/gtest/moz.build` registers the gtest of this folder (`TestStealthCanvasPageSnapshot.cpp`); the line is carried by fingerprint/webgl/parameters, which owns that file's hunk.

Port note: if Mozilla changes `CreatePattern` the renamed call is the signal.
