# fingerprint/media/bundled-h264-aac

Category: build, spoof
Prefs: none
Test: gtest:StealthBundledCodecs.FfvpxDecodesH264AndAac, gtest:StealthBundledCodecs.SystemFFmpegRefusesH264AndAac, FfvpxDecodesAnH264AnnexBFrame, FfvpxDecodesAdtsAac (dom/media/gtest/TestStealthBundledCodecs.cpp)

## What it does

On Linux x86_64 the bundled ffvpx decodes H.264 and AAC, so what the declaration says the browser can play it can also play on a machine with no system libavcodec. The decoders and parsers are copied unchanged from FFmpeg n9.0.1 (bf1b838f), LGPL like the rest of ffvpx; `media/ffvpx/README_STEALTH.md` says so. ffvpx is the first decoder `PDMFactory` asks, and the system libavcodec answers "no" for these two codecs, so no page reads or decodes them through the host. HEVC and every encoder are unchanged. Its `stealth.build` defines `PIC`, as FFmpeg's configure does: the CABAC inline assembly reads it, and without it libmozavcodec.so does not link (`build/stealth_check_build_files.py` checks it).

The piece has one switch, its line in `SERIES`: the folder is built on Linux x86_64 only (not Android), and a series without it builds the browser of before (no configure option). The files copied from FFmpeg, with their sha256 and origin path at that revision, are listed in `media/ffvpx/stealth_ffmpeg_sources.sha256`; `python tools/ffmpeg_sources.py` (a job of the series' checks) fails when a listed file is not the blob of that commit, when a file of the folder is neither listed nor named as ours, and when the release differs from the one `README_MOZILLA` declares for ffvpx at the Firefox tag.

## Hooks in Mozilla files

- `dom/media/platforms/ffmpeg/FFmpegDecoderModule.h`: the include, and `if (StealthFfvpxDecodes(codecId)) return media::DecodeSupportSet{};` in the support query: the module of the system libavcodec answers "no" (`StealthBundledCodecs.SystemFFmpegRefusesH264AndAac`).
- `media/ffvpx/config_override.h`, `libavcodec/codec_list.c`, `libavcodec/parser_list.c`: one include each that switches the two codecs and parsers on.
- `media/ffvpx/libavcodec/moz.build`, `libavcodec/x86/moz.build`, `libavutil/moz.build`: `include("stealth.build")` with our source lists, before `include("../ffvpxcommon.mozbuild")` (x86: before `FINAL_LIBRARY`); `libavutil/moz.build` also points `SYMBOLS_FILE` at `StealthAvutil.symbols`.
- `dom/media/gtest/moz.build`: our test.

## Taking the piece out

Remove the folder and its lines in `SERIES` and `tools/layout.py`, then
run `export` and `verify` (`identical`) on a source without the piece.
