# fingerprint/media/bundled-h264-aac

Category: build, spoof
Prefs: none
Test: gtest:StealthBundledCodecs.FfvpxDecodesH264AndAac (dom/media/gtest/TestStealthBundledCodecs.cpp)

## What it does

On Linux x86_64 the bundled ffvpx decodes H.264 and AAC, so what the declaration says the browser can play it can also play on a machine with no system libavcodec. The decoders and parsers are copied unchanged from FFmpeg n9.0.1 (bf1b838f), LGPL like the rest of ffvpx; `media/ffvpx/README_STEALTH.md` says so. ffvpx is the first decoder `PDMFactory` asks, and the system libavcodec answers "no" for these two codecs, so no page reads or decodes them through the host. HEVC and every encoder are unchanged. Its `stealth.build` defines `PIC`, as FFmpeg's configure does: the CABAC inline assembly reads it, and without it libmozavcodec.so does not link (`build/stealth_check_build_files.py` checks it).

The piece has one switch, its line in `SERIES`: the folder is built on Linux x86_64 only (not Android), and a series without it builds the browser of before (no configure option). The files copied from FFmpeg, with their sha256 and origin path at that revision, are listed in `media/ffvpx/stealth_ffmpeg_sources.sha256`. The objects FFmpeg's Makefiles link for these decoders are listed in `media/ffvpx/stealth_ffmpeg_objs.txt`, written by `build/stealth_gen_ffmpeg_objs.py`; the source check compares the build files with that list.

## Taking the piece out

Remove the folder and its lines in `SERIES` and `tools/layout.py`, then
`python tools/engine.py export --source <src> --head 7cfba7ea0a` and `python tools/engine.py verify --source <src> --head 7cfba7ea0a`: identical.
