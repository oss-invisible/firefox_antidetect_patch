# fingerprint/media/key-systems

Category: spoof
Prefs: none read directly
Test: TODO

## What it does

TODO: one paragraph, from the notes below.

## Hooks in Mozilla files

- `dom/media/eme/MediaKeySystemAccess.cpp` (GetKeySystemStatus (guard), include, already-hook): On a build without the Windows CDM the three PlayReady names are known and Available, as retail answers them.
- `dom/media/eme/MediaKeySystemAccessManager.cpp` (MediaKeySystemAccessManager::RequestMediaKeySystemAccess (first gate), include, already-hook): The first gate of requestMediaKeySystemAccess knows the three PlayReady names; the refusal of the configuration is written by Mozilla's code.
- `dom/media/gtest/moz.build` (UNIFIED_SOURCES, already-hook): Registration of TestStealthPlayReadyNames.cpp.

## Our own files

- `dom/media/eme/StealthPlayReadyNames.h`
- `dom/media/gtest/TestStealthPlayReadyNames.cpp`
