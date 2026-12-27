/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_image_StealthFetchDecodedImage_h
#define mozilla_image_StealthFetchDecodedImage_h

#include "mozilla/BasePrincipal.h"
#include "mozilla/image/FetchDecodedImage.h"
#include "mozilla/net/StealthContextRequest.h"
#include "nsContentUtils.h"
#include "nsIChannel.h"
#include "nsILoadInfo.h"
#include "nsIPrincipal.h"
#include "nsNetUtil.h"

namespace mozilla::image {

// A request the browser makes for a page carries the page's origin attributes.
//
// The principal of a moz-remote-image URL may say for which page the image is
// drawn: a null principal with the page's origin attributes. The request is
// then the one of a URL with no principal (the system principal as loading and
// triggering principal, the same flags and content type), with those
// attributes and the language, the user agent and the offline state of their
// context. Any other principal goes to FetchDecodedImage as it came.
inline RefPtr<FetchDecodedImagePromise> StealthFetchDecodedImage(
    nsIURI* aURI, gfx::IntSize aSize, nsIPrincipal* aPrincipal) {
  if (!aPrincipal->GetIsNullPrincipal()) {
    return FetchDecodedImage(aURI, aSize, aPrincipal);
  }
  // STEALTH-MIRROR(fetch-decoded-image-channel) FetchDecodedImage(nsIURI*,
  // gfx::IntSize, nsIPrincipal*, ...), image/FetchDecodedImage.cpp at
  // FIREFOX_162_0_2_RELEASE
  nsCOMPtr<nsIChannel> channel;
  nsresult rv = NS_NewChannel(
      getter_AddRefs(channel), aURI, nsContentUtils::GetSystemPrincipal(),
      nsILoadInfo::SEC_ALLOW_CROSS_ORIGIN_SEC_CONTEXT_IS_NULL,
      nsIContentPolicy::TYPE_INTERNAL_IMAGE);
  if (NS_FAILED(rv)) {
    return FetchDecodedImagePromise::CreateAndReject(rv, __func__);
  }
  net::StealthGiveTheRequestItsContext(channel,
                                       aPrincipal->OriginAttributesRef());
  return FetchDecodedImage(aURI, channel, aSize);
}

}  // namespace mozilla::image

#endif  // mozilla_image_StealthFetchDecodedImage_h
