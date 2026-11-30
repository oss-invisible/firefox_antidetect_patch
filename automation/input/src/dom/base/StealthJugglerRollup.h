/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef StealthJugglerRollup_h
#define StealthJugglerRollup_h

// What a popup of the browser window (the select dropdown, a context menu, an
// autocomplete list) does with a mouse press and with a wheel that Juggler
// sends: the decision of nsWindow::DealWithPopups (widget/windows/nsWindow.cpp),
// the glue the platform's window procedure runs before it processes a mouse
// message. A real mouse reaches the popup manager through it; an event that
// Juggler hands to the widget never passes the window procedure, so the door
// (StealthJugglerInput.h) runs the same decision on the same Mozilla object,
// the rollup listener (nsXULPopupManager).
//
// The decision is a function of the listener and of the screen rectangle of
// each popup widget, which the caller reads (`aBoundsOf`), so that a test can
// give both without a window. Header-only: the includers are the door and the
// gtest.

#include <cstdint>

#include "Units.h"
#include "mozilla/widget/nsAutoRollup.h"
#include "nsIRollupListener.h"
#include "nsIWidget.h"
#include "nsTArray.h"

namespace mozilla {

struct StealthMouseRollup {
  // The popup widget whose screen bounds hold the point: the event is
  // dispatched at it (as the window under the pointer receives a real one),
  // and a press there rolls nothing up. Null when the point is outside every
  // popup: the event goes to the window as before.
  nsIWidget* mPopup = nullptr;
  // The rollup consumed the press: it is not dispatched.
  bool mConsumed = false;
};

// STEALTH-MIRROR(eventisinsidewindow) nsWindow::EventIsInsideWindow, nsWindow.cpp:7584-7607 at FIREFOX_159_0_RELEASE
// The window's rectangle in screen coordinates against the point, PtInRect's
// half-open rectangle (left and top in, right and bottom out), which is
// LayoutDeviceIntRect::Contains. The input region margin of the platform's
// window is not read: nsIWidget does not expose it, and the select dropdown
// and the menus that Juggler meets have none.
inline bool StealthPointInsidePopup(const LayoutDeviceIntRect& aScreenBounds,
                                    const LayoutDeviceIntPoint& aScreenPoint) {
  return aScreenBounds.Contains(aScreenPoint);
}

// STEALTH-MIRROR(getpopupstorollup) nsWindow::GetPopupsToRollup, nsWindow.cpp:7610-7635 at FIREFOX_159_0_RELEASE
// Menus have submenus, and a point in a menu of the chain must not roll up the
// ones of its own type: false when the point is in a popup of the same type as
// the topmost (nothing rolls up, and aPopupWidget is that popup); otherwise
// true with the count of popups to roll up (all of them, or only those of the
// topmost's type when the point is in a menu higher in the chain, which is
// then aPopupWidget).
template <typename BoundsOf>
inline bool StealthPopupsToRollup(nsIRollupListener* aListener,
                                  const LayoutDeviceIntPoint& aScreenPoint,
                                  BoundsOf&& aBoundsOf, uint32_t* aCount,
                                  nsIWidget** aPopupWidget) {
  *aCount = UINT32_MAX;
  AutoTArray<nsIWidget*, 5> widgetChain;
  uint32_t sameTypeCount = aListener->GetSubmenuWidgetChain(&widgetChain);
  for (uint32_t i = 0; i < widgetChain.Length(); ++i) {
    nsIWidget* menu = widgetChain[i];
    if (StealthPointInsidePopup(aBoundsOf(menu), aScreenPoint)) {
      *aPopupWidget = menu;
      if (i < sameTypeCount) {
        return false;
      }
      *aCount = sameTypeCount;
      break;
    }
  }
  return true;
}

// STEALTH-MIRROR(dealwithpopups-press) nsWindow::DealWithPopups, nsWindow.cpp:7711-7733 at FIREFOX_159_0_RELEASE
// A mouse event at a screen point while a popup is open. The caller holds an
// nsAutoRollup across the dispatch (the last rolled-up popup is cleared when
// it goes out of scope), and has taken the event's input source as a mouse:
// the touch compatibility events of the platform do not roll popups up, and
// Juggler sends none.
//
// - the point is inside a popup: nothing rolls up and the event goes to that
//   popup's widget, for every type of event (the window under the pointer
//   takes a real one, press, move and release alike);
// - a press outside: the popups roll up, and the press is consumed or not as
//   the popup says, never for the right button;
// - a move or a release outside: nothing rolls up, the event goes to the
//   window.
// aButton is the DOM button (0 left, 1 middle, 2 right).
template <typename BoundsOf>
inline StealthMouseRollup StealthJugglerMouseRollup(
    nsIRollupListener* aListener, bool aIsPress,
    const LayoutDeviceIntPoint& aScreenPoint, int32_t aButton,
    int32_t aClickCount, BoundsOf&& aBoundsOf) {
  StealthMouseRollup result;
  if (!aListener) {
    return result;
  }
  nsIWidget* popup = aListener->GetRollupWidget();
  if (!popup) {
    return result;
  }
  if (StealthPointInsidePopup(aBoundsOf(popup), aScreenPoint)) {
    result.mPopup = popup;
    return result;
  }
  uint32_t popupsToRollup = UINT32_MAX;
  nsIWidget* inChain = nullptr;
  const bool outsideTheSameType =
      StealthPopupsToRollup(aListener, aScreenPoint, aBoundsOf,
                            &popupsToRollup, &inChain);
  result.mPopup = inChain;
  if (!aIsPress || !outsideTheSameType) {
    return result;
  }
  // The second press of a double click is WM_LBUTTONDBLCLK on Windows, a
  // message that DealWithPopups does not handle: the even presses of a run of
  // clicks roll nothing up.
  if (aClickCount > 0 && aClickCount % 2 == 0) {
    return result;
  }

  // STEALTH-MIRROR(dealwithpopups-rollup) nsWindow::DealWithPopups, nsWindow.cpp:7851-7896 at FIREFOX_159_0_RELEASE
  // Only the left press carries its point (the anchor test of
  // nsXULPopupManager::Rollup reads it, and so does the reopening guard of the
  // last rollup); the others roll up without one. Animations are allowed, as
  // for a mouse message.
  nsIRollupListener::RollupOptions rollupOptions{
      popupsToRollup,
      /* mPoint = */ nullptr,
      nsIRollupListener::AllowAnimations::Yes,
  };
  bool consume;
  LayoutDeviceIntPoint pos = aScreenPoint;
  if (aButton == 0) {
    rollupOptions.mPoint = &pos;
    nsIContent* lastRollup = nullptr;
    consume = aListener->Rollup(rollupOptions, &lastRollup);
    widget::nsAutoRollup::SetLastRollup(lastRollup);
  } else {
    consume = aListener->Rollup(rollupOptions);
  }
  // If we are NOT supposed to be consuming events, let it go through.
  result.mConsumed = consume && aButton != 2;
  return result;
}

// STEALTH-MIRROR(dealwithpopups-wheel) nsWindow::DealWithPopups, nsWindow.cpp:7761-7774 at FIREFOX_159_0_RELEASE
// A wheel at a screen point while a popup is open: true when the wheel is
// consumed (the page gets no event and nothing scrolls). Outside the popup the
// popup says whether it consumes the wheel and, apart, whether it rolls up on
// it (only the autocomplete list does): a select dropdown or a context menu
// consumes it and stays open. The point is not passed to the rollup. Inside
// the popup the wheel is the popup's own.
template <typename BoundsOf>
inline bool StealthJugglerWheelRollup(nsIRollupListener* aListener,
                                      const LayoutDeviceIntPoint& aScreenPoint,
                                      BoundsOf&& aBoundsOf) {
  if (!aListener) {
    return false;
  }
  nsIWidget* popup = aListener->GetRollupWidget();
  if (!popup || StealthPointInsidePopup(aBoundsOf(popup), aScreenPoint)) {
    return false;
  }
  bool consume = aListener->ShouldConsumeOnMouseWheelEvent();
  uint32_t popupsToRollup = UINT32_MAX;
  nsIWidget* inChain = nullptr;
  if (aListener->ShouldRollupOnMouseWheelEvent() &&
      StealthPopupsToRollup(aListener, aScreenPoint, aBoundsOf,
                            &popupsToRollup, &inChain)) {
    nsIRollupListener::RollupOptions rollupOptions{
        popupsToRollup,
        /* mPoint = */ nullptr,
        nsIRollupListener::AllowAnimations::Yes,
    };
    consume = aListener->Rollup(rollupOptions);
  }
  return consume;
}

}  // namespace mozilla

#endif  // StealthJugglerRollup_h
