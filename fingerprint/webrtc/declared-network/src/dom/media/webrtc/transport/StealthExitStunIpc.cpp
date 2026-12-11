/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): see StealthExitStun.h. The half that is not nICEr's: it decides which process
 * observes the exit and asks it, and it settles the promise of the parent.
 * A unit of its own because IPDL's headers and nICEr's do not mix (the binding is StealthExitStun.cpp). */

#include <functional>
#include <utility>

#include "StealthExitFamily.h"
#include "StealthExitStun.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/MozPromise.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/net/SocketProcessParent.h"
#include "nsCOMPtr.h"
#include "nsIEventTarget.h"
#include "nsIOService.h"
#include "nsIProxyInfo.h"
#include "nsISocketTransportService.h"
#include "nsITimer.h"
#include "nsNetCID.h"
#include "nsSOCKSUDPIOLayer.h"
#include "nsServiceManagerUtils.h"
#include "nsThreadUtils.h"

namespace mozilla {

namespace {

// The promise of one observation: settled by the answer or by the guard, whichever comes first. Main thread only.
class Settle final {
 public:
  NS_INLINE_DECL_REFCOUNTING(Settle)

  Settle() : mPromise(new GenericPromise::Private(__func__)) {}

  void Resolve(bool aObserved) {
    MOZ_ASSERT(NS_IsMainThread());
    mPromise->Resolve(aObserved, __func__);  // the second one is ignored by the promise
  }

  RefPtr<GenericPromise> Promise() { return mPromise; }

 private:
  ~Settle() = default;

  RefPtr<GenericPromise::Private> mPromise;
};

// Main thread of the parent. The ICE contexts of the PeerConnections live where their sockets are made: the socket process when the
// PeerConnections of the content processes use it (media.peerconnection.mtransport_process, and a socket process that is not
// disabled), the parent otherwise, where the observation runs by itself. A content process that makes its own ICE contexts (the
// pref off) has a deposit this observation does not reach: its PeerConnections gather on IPv4 alone, and NrSocketBase::CreateSocket
// refuses UDP to a PeerConnection with a proxy config in a content process anyway.
RefPtr<GenericPromise> ObserveExit(const StealthExitPlan& aPlan) {
  const nsCString servers = StealthExitStunServersText();
  return StealthExitObserveVia(aPlan, servers, [aPlan, servers](std::function<void(bool)>&& aAnswer) {
    if (!net::nsSOCKSUDPIOLayerSocketProcessMakesTheIceSockets()) {
      StealthExitObserveHere(aPlan, servers, std::move(aAnswer));
      return;
    }
    RefPtr<net::nsIOService> io = net::nsIOService::GetInstance();
    if (!io) {
      aAnswer(false);
      return;
    }
    // The socket process is launched if it is not yet (the PeerConnections need it all the same), and the request waits for it.
    io->CallOrWaitForSocketProcess([aPlan, servers, answer = std::move(aAnswer)] {
      RefPtr<net::SocketProcessParent> actor = net::SocketProcessParent::GetSingleton();
      if (!actor) {
        answer(false);
        return;
      }
      // A rejection (the actor is destroyed, the process died) is an answer of false: the wait is not left open.
      actor
          ->SendStealthObserveExit(servers, aPlan.mRoad == StealthExitRoad::Relay, aPlan.mHost, aPlan.mPort, aPlan.mUser,
                                   aPlan.mPass)
          ->Then(
              GetMainThreadSerialEventTarget(), __func__, [answer](bool aObserved) { answer(aObserved); },
              [answer](mozilla::ipc::ResponseRejectReason) { answer(false); });
    });
  });
}

}  // namespace

void StealthExitStunLimitGuard(std::function<void()>&& aFire) {
  // A one-shot timer the timer thread keeps alive until it fires. Only the process that observes can say the answer sooner.
  nsCOMPtr<nsITimer> timer;
  NS_NewTimerWithCallback(
      getter_AddRefs(timer), [fire = std::move(aFire)](nsITimer*) { fire(); }, StealthExitStunLimitMs(), nsITimer::TYPE_ONE_SHOT,
      "StealthExitStunLimit"_ns);
}

RefPtr<GenericPromise> StealthExitObserveVia(const StealthExitPlan& aPlan, const nsACString& aServers,
                                             std::function<void(std::function<void(bool)>&& aAnswer)>&& aAsk,
                                             StealthExitGuard&& aGuard) {
  MOZ_ASSERT(NS_IsMainThread());
  if (aPlan.mRoad == StealthExitRoad::None || StealthExitStunServersFrom(aServers).IsEmpty()) {
    return GenericPromise::CreateAndResolve(false, __func__);
  }
  // The answer of the process that observes ends the wait: true at the address, false at the fifth transmit of nICEr's client or at
  // the end of the clients. The guard is the last resort for a process that never answers (it does not start, it dies, the reply is
  // lost): it ends the wait with false, and the command waiting for it answers. An answer after the wait is ended changes nothing.
  RefPtr<Settle> settle = new Settle();
  aGuard([settle] { settle->Resolve(false); });
  aAsk([settle](bool aObserved) { settle->Resolve(aObserved); });
  return settle->Promise();
}

RefPtr<GenericPromise> StealthObserveLaunchExit(nsIProxyInfo* aProxy) {
  return ObserveExit(StealthExitPlanOf(aProxy, net::StealthLaunchExitHasIPv6()));
}

RefPtr<GenericPromise> StealthObserveContextExit(nsIProxyInfo* aProxy, bool aHasIPv6) {
  return ObserveExit(StealthExitPlanOf(aProxy, aHasIPv6));
}

}  // namespace mozilla
