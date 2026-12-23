/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// With zoom.stealth.focus.ignore_os_deactivation, GTK activates a window this
// session raises at once, as ::SetFocus does on Windows and HeadlessWidget
// does, not when X answers: input sent right after window.focus() finds the
// window active. The focus-in that arrives later finds it active already.

#ifndef STEALTH_WINDOW_FOCUS_GTK_H_
#define STEALTH_WINDOW_FOCUS_GTK_H_

#include <gtk/gtk.h>

#include "mozIDOMWindow.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "nsFocusManager.h"
#include "nsIBaseWindow.h"
#include "nsIDocShell.h"
#include "nsIWidget.h"
#include "nsIWindowMediator.h"
#include "nsPIDOMWindow.h"
#include "nsServiceManagerUtils.h"
#include "nsThreadUtils.h"

// The widget of a window, or null once its document is gone.
inline already_AddRefed<nsIWidget> StealthWidgetOf(
    nsPIDOMWindowOuter* aWindow) {
  if (!aWindow) {
    return nullptr;
  }
  nsCOMPtr<nsIBaseWindow> base = do_QueryInterface(aWindow->GetDocShell());
  if (!base) {
    return nullptr;
  }
  return base->GetMainWidget();
}

// The widget of the window the focus manager holds as active, or null.
inline already_AddRefed<nsIWidget> StealthActiveWidget() {
  nsFocusManager* fm = nsFocusManager::GetFocusManager();
  nsCOMPtr<nsPIDOMWindowOuter> active = fm ? fm->GetActiveWindow() : nullptr;
  return StealthWidgetOf(active);
}

// nsWindow::SetFocus(Raise::Yes): true when aToplevel is to be activated now.
inline bool StealthActivatesAtRaise(nsIWidget* aToplevel, bool aIsShown) {
  if (!mozilla::StaticPrefs::zoom_stealth_focus_ignore_os_deactivation() ||
      !aIsShown || !aToplevel->IsTopLevelWidget()) {
    return false;
  }
  nsCOMPtr<nsIWidget> active = StealthActiveWidget();
  return active != aToplevel;
}

// nsWindow::OnContainerFocusOutEvent, around "roll the menus up": false for the
// late focus-out of a window whose activation has already moved to another one,
// which rolled the menus up then: a menu opened since in the new window stays
// open.
inline bool StealthRollupAtFocusOut(nsIWidget* aLeft, bool aShouldRollupMenus) {
  if (!aShouldRollupMenus ||
      !mozilla::StaticPrefs::zoom_stealth_focus_ignore_os_deactivation()) {
    return aShouldRollupMenus;
  }
  nsCOMPtr<nsIWidget> active = StealthActiveWidget();
  return !active || active == aLeft;
}

// "unmap" of a window that took the focus below: when the window in front
// closes or is hidden, Windows activates the one that was active before. Here it
// is the one the window mediator saw active last (a closing window has left its
// list by then). Nothing when another window is active already.
inline void StealthFocusAtUnmap(GtkWidget*, gpointer) {
  NS_DispatchToMainThread(
      NS_NewRunnableFunction("StealthFocusAtUnmap", []() {
        nsCOMPtr<nsIWidget> active = StealthActiveWidget();
        if (active && active->IsVisible()) {
          return;
        }
        nsCOMPtr<nsIWindowMediator> mediator =
            do_GetService(NS_WINDOWMEDIATOR_CONTRACTID);
        if (!mediator) {
          return;
        }
        nsCOMPtr<mozIDOMWindowProxy> last;
        mediator->GetMostRecentWindow(nullptr, getter_AddRefs(last));
        if (!last) {
          return;
        }
        nsCOMPtr<nsIWidget> widget =
            StealthWidgetOf(nsPIDOMWindowOuter::From(last));
        if (widget && widget->IsVisible()) {
          widget->SetFocus(nsIWidget::Raise::Yes,
                           mozilla::dom::CallerType::System);
        }
      }));
}

// nsWindow::Show: the window that has just been shown takes the focus here when
// no window manager does it, with zoom.stealth.focus.ignore_os_deactivation.
// ::ShowWindow(SW_SHOWNORMAL) on Windows activates every dialog and top-level
// window it shows, a popup of window.open among them; not a menu or a tooltip
// (WindowType::Popup), an always-on-top window (but for Document
// Picture-in-Picture) or an alert. The same window hands the focus back when it
// is unmapped: a hook on "unmap" of its shell, since closing a window on GTK does
// not go through Show(false).
inline void StealthFocusAtShow(nsIWidget* aWindow, bool aShown,
                               bool aAlwaysOnTop,
                               mozilla::widget::PiPType aPiPType, bool aIsAlert,
                               bool aNoWindowManager) {
  if (!aShown || !aNoWindowManager || aIsAlert ||
      (aAlwaysOnTop && aPiPType != mozilla::widget::PiPType::DocumentPiP) ||
      !mozilla::StaticPrefs::zoom_stealth_focus_ignore_os_deactivation()) {
    return;
  }
  if (aWindow->GetWindowType() == mozilla::widget::WindowType::TopLevel ||
      aWindow->GetWindowType() == mozilla::widget::WindowType::Dialog) {
    auto* shell = static_cast<GtkWidget*>(
        aWindow->GetNativeData(NS_NATIVE_SHELLWIDGET));
    if (shell &&
        !g_object_get_data(G_OBJECT(shell), "stealth-focus-at-unmap")) {
      g_object_set_data(G_OBJECT(shell), "stealth-focus-at-unmap",
                        GINT_TO_POINTER(1));
      g_signal_connect(shell, "unmap", G_CALLBACK(StealthFocusAtUnmap),
                       nullptr);
    }
    aWindow->SetFocus(nsIWidget::Raise::Yes, mozilla::dom::CallerType::System);
  }
}

#endif  // STEALTH_WINDOW_FOCUS_GTK_H_
