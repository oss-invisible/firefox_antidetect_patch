# fingerprint/media/key-systems

Category: spoof
Prefs: none read directly
Test: gtest StealthPlayReadyNames.TheStatusKnowsTheWindowsNames; wrapper e2e tests/test_playready_names_answer_like_windows_e2e.py

## What it does

A retail Firefox on Windows knows the three PlayReady key systems (`com.microsoft.playready.recommendation`,
`.3000`, `.3000.clearlead`) and, when the site may not use the CDM, refuses their configuration ("Key system
configuration is not supported"). A build without the Media Foundation CDM refused the names themselves ("Key system is
unsupported"). The folder makes the names known on such a build; Mozilla's code writes the refusal.

## Hooks in Mozilla files

- `dom/media/eme/MediaKeySystemAccess.cpp` (GetKeySystemStatus (guard), include, already-hook): On a build without the Windows CDM the three PlayReady names are known and Available, as retail answers them.
- `dom/media/eme/MediaKeySystemAccessManager.cpp` (MediaKeySystemAccessManager::RequestMediaKeySystemAccess (first gate), include, already-hook): The first gate of requestMediaKeySystemAccess knows the three PlayReady names; the refusal of the configuration is written by Mozilla's code.
- `dom/media/gtest/moz.build` (UNIFIED_SOURCES, already-hook): Registration of TestStealthPlayReadyNames.cpp.

## Our own files

- `dom/media/eme/StealthPlayReadyNames.h`
- `dom/media/gtest/TestStealthPlayReadyNames.cpp`
