/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthHeadlessScreen.h"

#include "StealthDeclarationGate.h"
#include "gfxPlatform.h"
#include "mozilla/Assertions.h"
#include "mozilla/RefPtr.h"
#include "mozilla/StaticPrefs_layout.h"
#include "mozilla/UniquePtr.h"
#include "mozilla/dom/ContentParent.h"
#include "mozilla/widget/Screen.h"
#include "mozilla/widget/ScreenManager.h"
#include "nsCOMPtr.h"
#include "nsISimpleEnumerator.h"
#include "nsIWindowMediator.h"
#include "nsServiceManagerUtils.h"
#include "nsTArray.h"
#include "nsXULAppAPI.h"

namespace mozilla::widget {

LayoutDeviceIntRect StealthHeadlessScreenRect(
    const LayoutDeviceIntRect& aMozilla) {
  const Maybe<LayoutDeviceIntRect> declared =
      gfx::StealthDeclaredScreenDeviceRect();
  return declared ? *declared : aMozilla;
}

LayoutDeviceIntRect StealthHeadlessAvailRect(
    const LayoutDeviceIntRect& aMozilla) {
  const Maybe<LayoutDeviceIntRect> declared =
      gfx::StealthDeclaredAvailDeviceRect();
  return declared ? *declared : aMozilla;
}

CSSToLayoutDeviceScale StealthHeadlessScale(
    const CSSToLayoutDeviceScale& aMozilla) {
  if (!gfx::StealthEngineActive()) {
    return aMozilla;
  }
  const float declared = StaticPrefs::layout_css_devPixelsPerPx();
  return declared > 0.0f ? CSSToLayoutDeviceScale(declared) : aMozilla;
}

// STEALTH-MIRROR(headlessscreenhelper-ctor) HeadlessScreenHelper::HeadlessScreenHelper, HeadlessScreenHelper.cpp:30-39 at FIREFOX_159_0_RELEASE
// Mozilla's constructor builds the one Screen from the host's rectangle (twice:
// screen and available) and the default scale; ours builds it from the declared
// screen rectangle, the declared available rectangle and the declared scale,
// and keeps every other argument as Mozilla's.
StealthHeadlessScreenHelper::StealthHeadlessScreenHelper(
    const LayoutDeviceIntRect& aScreenRect) {
  AutoTArray<RefPtr<Screen>, 1> screenList;
  auto ret = MakeRefPtr<Screen>(
      aScreenRect, StealthHeadlessAvailRect(aScreenRect), 24, 24, 0,
      DesktopToLayoutDeviceScale(),
      StealthHeadlessScale(CSSToLayoutDeviceScale()), 96.0f,
      Screen::IsPseudoDisplay::No, Screen::IsHDR::No, 80.0f, 1000.0f);
  screenList.AppendElement(ret.forget());
  ScreenManager::Refresh(std::move(screenList));
}

#ifdef MOZ_DIAGNOSTIC_ASSERT_ENABLED
static bool NoContentProcessYet() {
  for ([[maybe_unused]] dom::ContentParent* parent :
       dom::ContentParent::AllProcesses(dom::ContentParent::eLive)) {
    return false;
  }
  return true;
}

static bool NoWindowYet() {
  nsCOMPtr<nsIWindowMediator> mediator =
      do_GetService(NS_WINDOWMEDIATOR_CONTRACTID);
  if (!mediator) {
    return true;
  }
  nsCOMPtr<nsISimpleEnumerator> windows;
  mediator->GetAppWindowEnumerator(nullptr, getter_AddRefs(windows));
  bool more = false;
  return !windows || NS_FAILED(windows->HasMoreElements(&more)) || !more;
}
#endif

void StealthRebuildHeadlessScreen() {
  if (!gfxPlatform::IsHeadless() || !XRE_IsParentProcess() ||
      !gfx::StealthEngineActive()) {
    return;
  }
  const Maybe<LayoutDeviceIntRect> declared =
      gfx::StealthDeclaredScreenDeviceRect();
  if (!declared) {
    return;
  }
  MOZ_DIAGNOSTIC_ASSERT(!gfxPlatform::Initialized(),
                        "the headless screen is rebuilt after graphics read it");
  MOZ_DIAGNOSTIC_ASSERT(NoContentProcessYet(),
                        "the headless screen is rebuilt after a content process "
                        "was given it");
  MOZ_DIAGNOSTIC_ASSERT(NoWindowYet(),
                        "the headless screen is rebuilt after a window was "
                        "sized on it");
  // The constructor of the helper builds the Screen and hands it to
  // ScreenManager::Refresh; its three values are the declared ones.
  ScreenManager::GetSingleton().SetHelper(
      MakeUnique<StealthHeadlessScreenHelper>(*declared));
}

}  // namespace mozilla::widget
