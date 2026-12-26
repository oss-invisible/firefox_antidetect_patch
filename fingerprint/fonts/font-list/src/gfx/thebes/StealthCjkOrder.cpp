/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthCjkOrder.h"

#include "gfxFont.h"
#include "gfxFontUtils.h"
#include "gfxPlatform.h"
#include "gfxPlatformFontList.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/Preferences.h"
#include "mozilla/StaticPrefs_stealthfox.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/dom/RemoteType.h"
#include "mozilla/intl/LocaleService.h"
#include "mozilla/intl/StealthSessionPrefs.h"

using mozilla::intl::LocaleService;

namespace {

// Main thread only, as FontPrefs::Init and the pref callbacks are.
bool sAssigned = false;
uint32_t sContainer = 0;
// The list of its own the FontPrefs of this process follow, empty while they
// follow the browser's values. Made when the container is first known, together
// with the callback on the pref.
mozilla::StaticAutoPtr<nsCString> sApplied;

// The list of this process's container, when it is a list of its own. False
// while the process has no container yet (the parent, a preallocated process),
// with no entry for it, and with the very languages the browser has (the default
// context, a context that asked for the session's language): those keep the
// browser's three values.
bool OwnList(nsACString& aList) {
  if (!sAssigned) {
    return false;
  }
  {
    auto declared = mozilla::StaticPrefs::stealthfox_language_containers();
    if (!mozilla::intl::ContainerLanguage(*declared, sContainer, aList)) {
      return false;
    }
  }
  nsAutoCString browserList;
  LocaleService::GetInstance()->GetAcceptLanguages(browserList);
  AutoTArray<nsCString, 5> own;
  AutoTArray<nsCString, 5> browser;
  gfxFontUtils::ParseFontList(aList, own);
  gfxFontUtils::ParseFontList(browserList, browser);
  return own != browser;
}

// The order in which a CJK character of text with no `lang` asks the pref fonts.
nsTArray<eFontPrefLang> CjkOrder(gfxPlatformFontList* aFontList) {
  eFontPrefLang langs[kMaxLenPrefLangList];
  uint32_t length = 0;
  aFontList->GetLangPrefs(langs, length, eFontPrefLang_CJKSet,
                          eFontPrefLang_Others);
  return nsTArray<eFontPrefLang>(langs, length);
}

// Computes the FontPrefs again when the list they follow changed. True when a
// CJK character now asks in another order.
bool FollowContainerList() {
  nsAutoCString own;
  if (!OwnList(own)) {
    own.Truncate();
  }
  if (own.Equals(*sApplied)) {
    return false;
  }
  sApplied->Assign(own);
  gfxPlatformFontList* fontList = gfxPlatformFontList::PlatformFontList(false);
  if (!fontList) {
    return false;
  }
  const nsTArray<eFontPrefLang> before = CjkOrder(fontList);
  fontList->ClearLangGroupPrefFonts();
  return CjkOrder(fontList) != before;
}

// A context that changes its language while it lives. Its pages are laid out
// again only when the order is another one: a page can read a reflow, and one
// with no change behind it is a difference.
void ContainerLanguagesChanged(const char* aPref, void* aData) {
  if (!FollowContainerList()) {
    return;
  }
  if (gfxFontCache* cache = gfxFontCache::GetCache()) {
    cache->Flush();
  }
  gfxPlatform::ForceGlobalReflow(gfxPlatform::GlobalReflowFlags::FontsChanged);
}

}  // namespace

void StealthCjkProcessContainer(const mozilla::dom::RemoteType& aRemoteType) {
  // Only the processes of web pages belong to a container: the others carry the
  // default attributes whatever context they serve, and a preallocated process
  // is told again.
  if (!aRemoteType.IsWeb()) {
    return;
  }
  sAssigned = true;
  sContainer = aRemoteType.UserContextId();
  if (!sApplied) {
    sApplied = new nsCString();
    mozilla::ClearOnShutdown(&sApplied);
    mozilla::Preferences::RegisterCallback(ContainerLanguagesChanged,
                                           "stealthfox.language.containers"_ns);
  }
  FollowContainerList();
}

nsCString StealthCjkAcceptLanguages(const nsACString& aAcceptLanguages) {
  nsAutoCString own;
  if (OwnList(own)) {
    return nsCString(own);
  }
  return nsCString(aAcceptLanguages);
}

nsCString StealthCjkAppLocale(const nsACString& aAppLocale) {
  nsAutoCString own;
  if (OwnList(own)) {
    return nsCString();
  }
  return nsCString(aAppLocale);
}

nsTArray<nsCString> StealthCjkSystemLocales(
    nsTArray<nsCString>&& aSystemLocales) {
  nsAutoCString own;
  if (OwnList(own)) {
    return nsTArray<nsCString>();
  }
  return std::move(aSystemLocales);
}
