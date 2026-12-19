/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthTRRRequest.h"

#include "mozilla/Maybe.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/net/StealthTRRContext.h"
#include "nsDebug.h"
#include "nsIChannel.h"
#include "nsString.h"

namespace mozilla::net {

bool StealthTRRApplyContext(const nsACString& aOriginSuffix,
                            nsIChannel* aChannel, nsresult* aRv) {
  const Maybe<OriginAttributes> context =
      StealthTRRContextOfSuffix(aOriginSuffix);
  // The container of the lookup was removed: its DoH request does not start,
  // and the lookup ends with the cancellation.
  if (context && StealthContextIsClosed(context->mUserContextId)) {
    *aRv = NS_ERROR_ABORT;
    return true;
  }
  *aRv = StealthApplyTRRContextToChannel(aChannel, context);
  NS_ENSURE_SUCCESS(*aRv, true);
  return false;
}

bool StealthTRRConnInfoUsable(const nsACString& aOriginSuffix,
                              bool aPrefValue) {
  return aPrefValue && StealthTRRContextOfSuffix(aOriginSuffix).isNothing();
}

}  // namespace mozilla::net
