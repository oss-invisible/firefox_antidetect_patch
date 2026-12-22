# fingerprint/canvas/color-profile

Category: build, spoof
Prefs: none read directly
Test: gtest:StealthColorProfile.TheBytesAreFixed

## What it does

With the engine on, the output colour profile is the same on every machine: the Windows sRGB display profile (header, white point and colorants extracted by gen_stealth_color_profile.py from the file Windows ships, its curve from the sRGB formula). Retail Firefox on Windows converts tagged images to that profile; the host profile is never read, on Windows or Linux, and the conversion is Firefox's own code.

## Hooks in Mozilla files

- `gfx/tests/gtest/moz.build` (?, already-hook): 
- `gfx/thebes/gfxPlatformGtk.cpp` (?, already-hook): 
- `gfx/thebes/gfxWindowsPlatform.cpp` (the block of ours after the includes, and the first line of gfxWindowsPlatform::GetPlatformCMSOutputProfileData_Impl, before the pref and GetICMProfileW, already-hook): With the engine on, the output colour profile is the one the engine declares (the Windows sRGB display profile, built from its values and the sRGB curve), and the monitor profile (GetICMProfileW) is never read.
- `gfx/thebes/moz.build` (?, already-hook): 

## Our own files

- `gfx/tests/gtest/TestStealthColorProfile.cpp`
- `gfx/thebes/StealthColorProfile.cpp`
- `gfx/thebes/StealthColorProfile.h`
- `gfx/thebes/StealthColorProfile.mozbuild`
- `gfx/thebes/StealthColorProfileData.inc`
- `gfx/thebes/gen_stealth_color_profile.py`
