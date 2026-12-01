/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_widget_StealthHeadlessFrame_h
#define mozilla_widget_StealthHeadlessFrame_h

// The frame of a headless window is the declared Windows frame. A headless
// widget has no non-client area of its own (its client area is its bounds and
// NormalSizeModeClientToWindowMargin is empty), so every size Firefox derives
// from "the window minus its frame" (SizeShell, SizeOpenedWindow,
// SizeShellToWithLimit, the size constraints) ran on a frame of zero. Here the
// margin is the one the core declares for Windows, and a headless window has
// ONE client area: its bounds minus that margin, the margin of the size mode
// it is in. Every reader gets it: the listener and the compositor widget are
// told its size (HeadlessWidget::ResizeInternal), and the getters of the
// widget (GetClientBounds, GetClientOffset, NormalSizeModeClientToWindowMargin)
// answer it, so the chrome docshell's first size, ResizeClient and the
// compositor's initial size read the same area as the listener.
//
// With the engine off, or for a widget that is not a headless top-level
// window, each answer is Mozilla's value.

#include "Units.h"

class nsIWidget;

namespace mozilla::widget {

// HeadlessWidget::NormalSizeModeClientToWindowMargin (and with it
// nsIWidget::NormalSizeModeClientToWindowSizeDifference): the margin the
// widget's own answer gave (aMozilla), or the declared frame's
// (StealthDeclaredClientToWindowMargin).
LayoutDeviceIntMargin StealthClientToWindowMargin(
    nsIWidget* aWidget, const LayoutDeviceIntMargin& aMozilla);

// The margin from the window to its client area in the size mode the widget is
// in: the normal margin in the normal size mode, the maximized margin (a border
// on every side, StealthDeclaredMaximizedClientToWindowMargin) when maximized.
// A fullscreen headless window fills the screen and has no margin, and so does
// a widget that is not a declared headless frame. The one margin the
// listener's size, GetClientBounds and GetClientOffset are all made from.
LayoutDeviceIntMargin StealthHeadlessClientMargin(nsIWidget* aWidget);

// HeadlessWidget::ResizeInternal: the size the listener and the compositor
// widget are told, aBounds (the window) as Mozilla has it, minus
// StealthHeadlessClientMargin.
LayoutDeviceIntSize StealthHeadlessClientSize(
    nsIWidget* aWidget, const LayoutDeviceIntSize& aBounds);

// HeadlessWidget::GetClientBounds: aBounds (the window) deflated by
// StealthHeadlessClientMargin: the origin moves by the offset and the size is
// StealthHeadlessClientSize.
LayoutDeviceIntRect StealthHeadlessClientBounds(
    nsIWidget* aWidget, const LayoutDeviceIntRect& aBounds);

// HeadlessWidget::ApplySizeModeSideEffects, the maximized case: the size the
// window is given, aWidth x aHeight as Mozilla has it (the host's screen), or
// the declared maximized window: the declared work area inflated by the border on
// each side, at (-border, -border), as a maximized Windows window is. The
// window is moved and resized without leaving the size mode. With the engine
// off, or for a widget that is not a headless top-level window, Mozilla's
// size.
void StealthMaximizedResize(nsIWidget* aWidget, int32_t aWidth, int32_t aHeight,
                            bool aRepaint);

// The client area of a window of aBounds: aBounds minus aMargin, and never
// negative. Pure.
LayoutDeviceIntSize StealthClientSizeWithin(
    const LayoutDeviceIntSize& aBounds, const LayoutDeviceIntMargin& aMargin);

}  // namespace mozilla::widget

#endif  // mozilla_widget_StealthHeadlessFrame_h
