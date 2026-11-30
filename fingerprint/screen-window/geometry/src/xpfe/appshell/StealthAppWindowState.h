/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// A window of the engine writes no state of its own. A fresh retail profile
// stores nothing about a window until the user changes it, and the persistence
// write that follows a resize 500 ms later (SIZE_PERSISTENCE_TIMEOUT) raced
// with a window being sized from the declaration: whichever came first decided
// the size another read of the profile found. With nothing stored, the profile
// stays what it was when the run began. Header-only and included by
// AppWindow.cpp alone.

#ifndef STEALTH_APPWINDOW_STATE_H_
#define STEALTH_APPWINDOW_STATE_H_

#include "StealthDeclarationGate.h"

// AppWindow::MaybeSavePersistentPositionAndSize and
// AppWindow::MaybeSavePersistentMiscAttributes: true when the engine is on, and
// Mozilla's body, which writes the window's size, position and size mode to the
// document and to the local store, is then skipped.
inline bool StealthKeepsFreshWindowState() {
  return mozilla::gfx::StealthEngineActive();
}

#endif  // STEALTH_APPWINDOW_STATE_H_
