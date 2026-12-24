/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthLoadInfo_h
#define mozilla_net_StealthLoadInfo_h

#include <stdint.h>

#include "nscore.h"

namespace mozilla {

namespace net {

class LoadInfo;

// The copy of a LoadInfo (Clone, CloneWithNewSecFlags and CloneForNewRequest
// all go through LoadInfo's copy constructor) keeps the identifier of the load
// it belongs to (nsILoadInfo.jugglerLoadIdentifier), so a redirect's request
// is still the navigation's. Called as the one statement of the copy
// constructor's body: the member is the one that constructor leaves at its
// default, and nothing runs between the init list and the body. The hook passes
// the source's member (`rhs.mJugglerLoadIdentifier`, read inside LoadInfo's own
// constructor, so no accessor and no const_cast is needed here).
void StealthLoadInfoCopied(LoadInfo* aThis, const uint64_t& aRhsIdentifier);

}  // namespace net
}  // namespace mozilla

#endif  // mozilla_net_StealthLoadInfo_h
