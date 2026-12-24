/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthTRRRequest.h"

#include "StealthRoute.h"
#include "mozilla/StaticPrefs_network.h"
#include "mozilla/net/StealthTRRContext.h"
#include "nsDebug.h"
#include "nsIChannel.h"
#include "nsString.h"

namespace mozilla::net {

bool StealthTRRApplyContext(const nsACString& aOriginSuffix,
                            nsIChannel* aChannel, nsresult* aRv,
                            uint32_t* aTimeoutMs) {
  const Maybe<OriginAttributes> context =
      StealthTRRContextOfSuffix(aOriginSuffix);
  *aRv = StealthApplyTRRContextToChannel(aChannel, context);
  NS_ENSURE_SUCCESS(*aRv, true);
  // A request with a time of its own (the confirmation of a road) keeps it.
  if (aTimeoutMs && !*aTimeoutMs) {
    const Maybe<StealthRoad> road = StealthRoadOf(
        context ? context->mUserContextId : 0, nullptr, nullptr);
    if (road && road->mProxy != StealthRouteProxy::kNone) {
      // The two rounds of a connection (the HTTPS record, then the address) run one after the other. Where the connection goes by name
      // anyway, or can fall back to it, a round has the time of a lookup of the mode 2; where it needs the address, half the time of
      // the TRR-only mode, so that the phase ends in that time, not in twice that time.
      const StealthRoute route =
          StealthRouteFor(*road, StealthRouteDestination::kName);
      *aTimeoutMs =
          route.mNameFallback || route.mNameToProxy
              ? StaticPrefs::network_trr_request_timeout_ms()
              : StaticPrefs::network_trr_request_timeout_mode_trronly_ms() / 2;
    }
  }
  return false;
}

bool StealthTRRConnInfoUsable(const nsACString& aOriginSuffix,
                              bool aPrefValue) {
  return aPrefValue && StealthTRRContextOfSuffix(aOriginSuffix).isNothing();
}

}  // namespace mozilla::net
