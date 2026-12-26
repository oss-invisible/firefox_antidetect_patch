/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The CJK fallback order of text with no `lang` is computed by Mozilla, once per
// process (gfxPlatformFontList::FontPrefs::Init), from three values of the
// browser: the accept-language list, the app locale and the system locales. A
// content process serves one container, and a container with a language list of
// its own (stealthfox.language.containers) has to hand Init its own three
// values: its pages then ask the fonts in the order a Firefox of that language
// has, and Mozilla's computation runs as it is.

#ifndef GFX_STEALTHCJKORDER_H
#define GFX_STEALTHCJKORDER_H

#include "nsString.h"
#include "nsTArray.h"

namespace mozilla::dom {
class RemoteType;
}

// First thing of ContentChild::RecvSetRemoteType: the container this process
// serves, before any document. The FontPrefs computed until then are computed
// again when the container has a list of its own.
void StealthCjkProcessContainer(const mozilla::dom::RemoteType& aRemoteType);

// The three inputs of FontPrefs::Init. Each returns its argument unless the
// container of this process has a list of its own. With one, the accept list is
// that list, and there is no app locale and no system locale: the browser's are
// of another language, and the container's languages are all in its list.
nsCString StealthCjkAcceptLanguages(const nsACString& aAcceptLanguages);
nsCString StealthCjkAppLocale(const nsACString& aAppLocale);
nsTArray<nsCString> StealthCjkSystemLocales(
    nsTArray<nsCString>&& aSystemLocales);

#endif  // GFX_STEALTHCJKORDER_H
