# fingerprint/fonts/idwr

Category: build
Prefs: `zoom.stealth.libraries.enabled` (declared by platform/prefs), `javascript.options.use_fdlibm_for_sin_cos_tan`
Test: the gtest `Idwr.TexturesAreDirectWrites` (gfx/idwr/tests/gtest/TestIdwr.cpp: golden textures of DirectWrite, read in libxul; its suite `Idwr.*` must be in the default gtest filter of release.yml, G20/G42). It checks the library in isolation, not the text the browser draws.
For the math: the gtests `IdwrLibm.*` and, outside Windows, `IdwrLibmXul.*` (gfx/idwr/tests/gtest/TestIdwrLibm.cpp, vectors written by tests/gen_libm_vectors.py from ucrtbase.dll) and the wrapper's `tests/test_the_math_of_a_page_is_the_retail_windows_one_e2e.py` (retail readings, the dynamic symbols of libxul.so, the flag off).

## What it does

`gfx/idwr` is the text rasterizer of invisible_DWriteCore: DirectWrite 10.0.26100.9711
in portable C, vendored at the commit in `gfx/idwr/moz.yaml` (fix it upstream and
vendor again, never here). It is built into libxul on x86_64 and aarch64 (`gfx/moz.build` `DIRS += ["idwr"]`,
`FINAL_LIBRARY = "xul"`) and its text rasterizer is called only by its gtest `Idwr.*`: the one includer of
`idwr/idwr.h` is `gfx/idwr/tests/gtest/TestIdwr.cpp`. Canvas and page text do not go
through it: on Windows the system DWrite.dll rasterizes, on Linux FreeType does.
Nothing of Mozilla's text drawing changes in this folder.

## The math (outside Windows)

A page reads libm's results (Math.*, calc() with sin, pow and the others, rotation
matrices), and glibc differs from retail Windows' ucrtbase.dll in the last bit of some:
Math.pow(29.5, -4.75) is one call that tells. `gfx/idwr/libm_ucrt.c` gives all of libxul
(C++, Rust, SpiderMonkey and its JIT) hidden definitions of sin, cos, tan, pow, exp, log
and the other names, so no code of Mozilla's changes and libxul imports none of them.
Each is a jump through a table of pointers, as a DLL import is on retail; the table is born
on idwr_math's ports, with the fma instruction where the CPU has it and software fma with
the same results where it does not. `mozilla::StealthBindMath()` points it at the host
libm when `zoom.stealth.libraries.enabled` is off.

The reference is the FMA3 branch of ucrtbase.dll 10.0.26100.10248: over 110 billion inputs
the 22 ported functions differ from it in 0 results. Against the SSE2 branch the same
ports differ in 29,494,746 results (among them sinf 44,232, cosf 18,018, pow 1,711, tanf 0).
cbrt, cbrtf and log2 differ in 0 results.

GPU, RDD and utility processes do not pass the call and stay on the ports. That
is accepted: the flag off is a comparison state for what page script and layout compute, in the
parent and content processes, and those three would each need a further call in Mozilla code.

## Hooks in Mozilla files

- `gfx/moz.build` (registration, top level, before `TEST_DIRS`, a Mozilla line on each side): `DIRS += ["idwr"]`. One line with the marker, outside Mozilla's `DIRS` list. Without it libxul has no idwr and the text e2e is red.
- `modules/libpref/Preferences.cpp` (include, and two anchored calls): `mozilla::StealthBindMath()` where the parent has read user.js and where a content process has applied the parent's prefs. The line serves the libraries turned off (`zoom.stealth.libraries.enabled` false): libm is born bound to the rebuilt one and the line moves the parent to the host's libm; without it the flag off leaves libxul on the ports.
- `modules/libpref/init/StaticPrefList.yaml` (declared value): `javascript.options.use_fdlibm_for_sin_cos_tan` false outside Windows too, as on retail Windows.

## Our own files

- `gfx/idwr/IdwrHost.cpp`
- `gfx/idwr/libm_ucrt.c`
- `gfx/idwr/libm_ucrt.h`
- `gfx/idwr/src/idwr/idwr_math_hwfma.c`
- `gfx/idwr/moz.build`
- `gfx/idwr/moz.yaml`
- `gfx/idwr/sources.mozbuild`
- `gfx/idwr/src/cff/cff_math.c`
- `gfx/idwr/src/cff/cff_port.h`
- `gfx/idwr/src/cff/cscan.c`
- `gfx/idwr/src/cff/cscan.h`
- `gfx/idwr/src/cff/dropout.c`
- `gfx/idwr/src/cff/front.c`
- `gfx/idwr/src/cff/front.h`
- `gfx/idwr/src/cff/glue.c`
- `gfx/idwr/src/cff/hint.c`
- `gfx/idwr/src/cff/interp_loop.c`
- `gfx/idwr/src/cff/interp.h`
- `gfx/idwr/src/cff/interp_procs.c`
- `gfx/idwr/src/cff/parse.c`
- `gfx/idwr/src/cff/path.c`
- `gfx/idwr/src/cff/qreduce.c`
- `gfx/idwr/src/cff/setup.c`
- `gfx/idwr/src/idwr/cffraster.c`
- `gfx/idwr/src/idwr/cffraster.h`
- `gfx/idwr/src/idwr/color.c`
- `gfx/idwr/src/idwr/face.c`
- `gfx/idwr/src/idwr/face.h`
- `gfx/idwr/src/idwr/fallback.c`
- `gfx/idwr/src/idwr/fallback_nls.h`
- `gfx/idwr/src/idwr/fallback_tables.h`
- `gfx/idwr/src/idwr/font.c`
- `gfx/idwr/src/idwr/fullwidth_tables.h`
- `gfx/idwr/src/idwr/gdimetrics.c`
- `gfx/idwr/src/idwr/glyphrun.c`
- `gfx/idwr/src/idwr/idwr.h`
- `gfx/idwr/src/idwr/idwr_fallback.h`
- `gfx/idwr/src/idwr/idwr_internal.h`
- `gfx/idwr/src/idwr/idwr_math.c`
- `gfx/idwr/src/idwr/idwr_math.h`
- `gfx/idwr/src/idwr/idwr_math_tables.h`
- `gfx/idwr/src/idwr/lcid_table.h`
- `gfx/idwr/src/idwr/metrics.c`
- `gfx/idwr/src/idwr/mode.c`
- `gfx/idwr/src/idwr/nameweight.c`
- `gfx/idwr/src/idwr/outline.c`
- `gfx/idwr/src/idwr/sbit.c`
- `gfx/idwr/src/idwr/texture.c`
- `gfx/idwr/src/idwr/ttraster.c`
- `gfx/idwr/src/idwr/ttraster.h`
- `gfx/idwr/src/idwr/variation.c`
- `gfx/idwr/src/truetype/fatal.h`
- `gfx/idwr/src/truetype/fp_exact.h`
- `gfx/idwr/src/truetype/glyphrun_helpers.c`
- `gfx/idwr/src/truetype/glyphrun_layout.c`
- `gfx/idwr/src/truetype/glyphrun_tables.h`
- `gfx/idwr/src/truetype/glyphrun_texture.c`
- `gfx/idwr/src/truetype/interp.c`
- `gfx/idwr/src/truetype/native.c`
- `gfx/idwr/src/truetype/native.h`
- `gfx/idwr/src/truetype/orig.c`
- `gfx/idwr/src/truetype/orig.h`
- `gfx/idwr/src/truetype/orig_ports.h`
- `gfx/idwr/src/truetype/outline_driver.c`
- `gfx/idwr/src/truetype/outline_driver.h`
- `gfx/idwr/src/truetype/outline_stream.c`
- `gfx/idwr/src/truetype/portable.h`
- `gfx/idwr/src/truetype/scaler_fs.c`
- `gfx/idwr/src/truetype/scaler_fsg.c`
- `gfx/idwr/src/truetype/scaler_init.c`
- `gfx/idwr/src/truetype/scaler_orient.c`
- `gfx/idwr/src/truetype/scaler_sbit.c`
- `gfx/idwr/src/truetype/scaler_scl.c`
- `gfx/idwr/src/truetype/scaler_sfac.c`
- `gfx/idwr/src/truetype/scan_contour.c`
- `gfx/idwr/src/truetype/scan_fill.c`
- `gfx/idwr/src/truetype/scan_glyph.c`
- `gfx/idwr/src/truetype/scan_gray.c`
- `gfx/idwr/src/truetype/scan_line.c`
- `gfx/idwr/src/truetype/scan_measure.c`
- `gfx/idwr/src/truetype/scan_setup.c`
- `gfx/idwr/src/truetype/scan_spline.c`
- `gfx/idwr/src/truetype/tt_state.h`
