/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthHeadlessFrame.h"

#include <algorithm>

#include "StealthDeclarationGate.h"
#include "mozilla/widget/HeadlessWidget.h"
#include "nsIAppWindow.h"
#include "nsIWebBrowserChrome.h"
#include "nsIWidget.h"
#include "nsIWidgetListener.h"

namespace mozilla::widget {

namespace {

// The widgets that have a window frame: the top-level windows and the dialogs.
// A popup (a menu, a tooltip), a child and the invisible window are drawn
// without one.
bool HasWindowFrame(nsIWidget* aWidget) {
  const auto type = aWidget->GetWindowType();
  return type == widget::WindowType::TopLevel ||
         type == widget::WindowType::Dialog;
}

// Windows gives a window the custom titlebar when its document asks for it
// (the customtitlebar attribute). browser.xhtml asks and a window a page opens
// as a popup never has it: that is the window whose chrome flags carry no
// toolbar (CHROME_MINIMAL_POPUP). The same flags are what the window was
// created with, known before its document, so the margin is the same from the
// first size on.
bool HasCustomTitlebar(nsIWidget* aWidget) {
  nsIWidgetListener* listener = aWidget->GetWidgetListener();
  nsIAppWindow* appWindow = listener ? listener->GetAppWindow() : nullptr;
  if (!appWindow) {
    return false;
  }
  uint32_t flags = 0;
  if (NS_FAILED(appWindow->GetChromeFlags(&flags))) {
    return false;
  }
  return !!(flags & nsIWebBrowserChrome::CHROME_TOOLBAR);
}

// Every caller is a HeadlessWidget (its overrides and its ResizeInternal), a
// widget that only exists when the process is headless.
bool IsDeclaredHeadlessFrame(nsIWidget* aWidget) {
  return gfx::StealthEngineActive() && HasWindowFrame(aWidget);
}

}  // namespace

LayoutDeviceIntMargin StealthClientToWindowMargin(
    nsIWidget* aWidget, const LayoutDeviceIntMargin& aMozilla) {
  if (!IsDeclaredHeadlessFrame(aWidget)) {
    return aMozilla;
  }
  const Maybe<gfx::StealthWindowFrame> frame = gfx::StealthDeclaredWindowFrame();
  if (!frame) {
    return aMozilla;
  }
  return gfx::StealthDeclaredClientToWindowMargin(*frame,
                                                  HasCustomTitlebar(aWidget));
}

LayoutDeviceIntSize StealthClientSizeWithin(
    const LayoutDeviceIntSize& aBounds, const LayoutDeviceIntMargin& aMargin) {
  return LayoutDeviceIntSize(
      std::max(0, aBounds.width - aMargin.LeftRight()),
      std::max(0, aBounds.height - aMargin.TopBottom()));
}

LayoutDeviceIntMargin StealthHeadlessClientMargin(nsIWidget* aWidget) {
  if (!IsDeclaredHeadlessFrame(aWidget)) {
    return LayoutDeviceIntMargin();
  }
  const nsSizeMode mode = aWidget->SizeMode();
  if (mode == nsSizeMode_Normal) {
    return StealthClientToWindowMargin(aWidget, LayoutDeviceIntMargin());
  }
  if (mode == nsSizeMode_Maximized) {
    const Maybe<gfx::StealthWindowFrame> frame =
        gfx::StealthDeclaredWindowFrame();
    if (frame) {
      return gfx::StealthDeclaredMaximizedClientToWindowMargin(
          *frame, HasCustomTitlebar(aWidget));
    }
  }
  return LayoutDeviceIntMargin();
}

LayoutDeviceIntSize StealthHeadlessClientSize(
    nsIWidget* aWidget, const LayoutDeviceIntSize& aBounds) {
  if (!IsDeclaredHeadlessFrame(aWidget)) {
    return aBounds;
  }
  return StealthClientSizeWithin(aBounds, StealthHeadlessClientMargin(aWidget));
}

LayoutDeviceIntRect StealthHeadlessClientBounds(
    nsIWidget* aWidget, const LayoutDeviceIntRect& aBounds) {
  if (!IsDeclaredHeadlessFrame(aWidget)) {
    return aBounds;
  }
  const LayoutDeviceIntMargin margin = StealthHeadlessClientMargin(aWidget);
  return LayoutDeviceIntRect(
      aBounds.TopLeft() + LayoutDeviceIntPoint(margin.left, margin.top),
      StealthClientSizeWithin(aBounds.Size(), margin));
}

// The overrides declared in HeadlessWidget.h: one call each, so the getters
// answer the area the listener is told.
LayoutDeviceIntRect HeadlessWidget::GetClientBounds() {
  return StealthHeadlessClientBounds(this, GetBounds());
}

LayoutDeviceIntPoint HeadlessWidget::GetClientOffset() {
  const LayoutDeviceIntMargin margin = StealthHeadlessClientMargin(this);
  return LayoutDeviceIntPoint(margin.left, margin.top);
}

LayoutDeviceIntMargin HeadlessWidget::NormalSizeModeClientToWindowMargin() {
  return StealthClientToWindowMargin(this, LayoutDeviceIntMargin());
}

void StealthMaximizedResize(nsIWidget* aWidget, int32_t aWidth, int32_t aHeight,
                            bool aRepaint) {
  const Maybe<LayoutDeviceIntRect> maximized =
      IsDeclaredHeadlessFrame(aWidget) ? gfx::StealthDeclaredMaximizedWindow()
                                       : Nothing();
  if (!maximized) {
    aWidget->Resize(DesktopSize(aWidth, aHeight), aRepaint);
    return;
  }
  // The headless desktop pixel is the device pixel (the screen's contents
  // scale is 1), so the declared rectangle is the same number in both. The
  // rectangle overload moves without changing the size mode, as Mozilla's own
  // MoveInternal does.
  aWidget->Resize(DesktopRect(maximized->X(), maximized->Y(),
                              maximized->Width(), maximized->Height()),
                  aRepaint);
}

}  // namespace mozilla::widget
