/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh)
//
// The scaffold of the red-on-old run of the gtest of the warm (TestStealthTRRWarm.cpp), never merged: on the code without the warm, only
// the access struct the gtest makes the channel of the DoH server through, StealthTRRWarmAccess::CreateDoHChannel, which calls
// DNSUtils::CreateChannelHelper as TRR does (the friend declaration of DNSUtils.h). No warm, no guard in TRRServiceChannel::Connect, no
// mark read and no Proxy-Authorization on the speculative tunnel: what the gtest proves is absent.

#ifndef mozilla_net_StealthTRRWarm_h
#define mozilla_net_StealthTRRWarm_h

#include "DNSUtils.h"
#include "nscore.h"

class nsIChannel;
class nsIURI;

namespace mozilla::net {

struct StealthTRRWarmAccess {
  static nsresult CreateDoHChannel(nsIURI* aUri, nsIChannel** aResult) { return DNSUtils::CreateChannelHelper(aUri, aResult); }
};

}  // namespace mozilla::net

#endif  // mozilla_net_StealthTRRWarm_h
