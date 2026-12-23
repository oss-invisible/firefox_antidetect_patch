/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef GFX_STEALTHLIBRARIES_H
#define GFX_STEALTHLIBRARIES_H

namespace mozilla {

/**
 * Whether the engine's own rebuilds of system libraries are used: the answer of
 * the static pref zoom.stealth.libraries.enabled (true by default).
 *
 * The rule: every call into a rebuilt library goes through this one function,
 * and with it false the caller takes Mozilla's own path, unchanged. No caller
 * reads the pref itself and none decides on another condition.
 *
 * Callers: StealthBindMath below and idwr's gtest (gfx/idwr/tests/gtest).
 *
 * Declared here, outside gfx/idwr, so that a caller reads the declaration
 * without the closed directory; defined in gfx/idwr/IdwrHost.cpp, so a build
 * that has no rebuilt library has no definition and no caller.
 */
bool StealthUsesInvisibleLibraries();

/**
 * Outside Windows libxul's sin, cos, tan, pow, exp, log and the other math names are
 * idwr's ports of ucrtbase.dll (gfx/idwr/libm_ucrt.c) from the moment libxul is loaded.
 * This points them at the system's libm when the answer above is false. Called once per
 * process as soon as its prefs are read, before any page; no-op on Windows.
 */
void StealthBindMath();

}  // namespace mozilla

#endif  // GFX_STEALTHLIBRARIES_H
