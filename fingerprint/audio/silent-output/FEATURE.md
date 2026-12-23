# fingerprint/audio/silent-output

Category: spoof
Prefs: zoom.stealth.audio.start_delay_min_ms, zoom.stealth.audio.start_delay_max_ms (read with the declared sample rate and latency of the sibling folders)
Test: wrapper `tests/test_audio_plays_without_a_device_e2e.py`; gtest `StealthSilentCubeb.*`

## What it does

On a host without an audio output device a retail Windows PC does not exist, so a page must not see one: with a declared output and no device, `AudioContext` runs, `currentTime` advances, `<audio>` plays and ends. After `cubeb_init`, `StealthSilentCubeb` replaces the context's operations with a silent output that asks for data and advances its position as a WASAPI shared stream does. It acts only when the output is declared and the host reports no output device; otherwise Firefox keeps its own backend.

The first stream of a process takes a time to start drawn uniformly between the two prefs, as the first WASAPI stream of a process does on retail (137 to 552 ms measured at each launch of one PC; the later ones 5 to 17 ms). The wait is in the audio thread and closing does not wait for it. -1 in either pref is no delay.

A device plugged in after the context was created is not picked up: the process stays silent until the browser restarts.

## Hooks in Mozilla files

- `dom/media/CubebUtils.cpp` (GetCubebUnlocked): one call after `cubeb_init`.
- `dom/media/gtest/moz.build`: registers the gtest.
- `dom/media/moz.build`: builds `StealthSilentCubeb.cpp` on its own, because it defines `struct cubeb` as MockCubeb does.

## Our own files

- `dom/media/StealthSilentCubeb.cpp`
- `dom/media/StealthSilentCubeb.h`
- `dom/media/gtest/TestStealthSilentCubeb.cpp`
