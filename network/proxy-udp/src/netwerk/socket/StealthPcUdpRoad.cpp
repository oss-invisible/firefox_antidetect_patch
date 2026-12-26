/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/proxy-udp): see StealthPcUdpRoad.h.

#include "StealthPcUdpRoad.h"

#include <map>
#include <utility>

#include "mozilla/Maybe.h"
#include "mozilla/StaticMutex.h"
#include "mozilla/StaticPrefs_network.h"
#include "nsIProxyInfo.h"
#include "nsThreadUtils.h"

namespace mozilla::net {

namespace {

struct RoadEntry {
  PcUdpRoadState mState = PcUdpRoadState::Inherit;
  PcUdpProxy::Kind mKind = PcUdpProxy::Kind::Resolving;
  PcUdpProxy::Socks5Info mInfo;
};

struct RoadTable {
  Maybe<RoadEntry> mLaunch;
  std::map<uint32_t, RoadEntry> mContexts;
};

StaticMutex sRoadMutex;

// Under sRoadMutex. A function-local static that is not destroyed: a socket thread may still ask at shutdown. A context that ended keeps its
// entry for the life of the browser, as Juggler keeps the proxy of a context that ended for its requests in flight (GoneContexts.js): a
// PeerConnection that outlives its context has the road its context had, and the ids are never reused, so nothing else reads the entry.
RoadTable& TheRoadTable() {
  static auto* sTable = new RoadTable();
  return *sTable;
}

}  // namespace

void StealthPcUdpRoadKeep(bool aForContext, uint32_t aUserContextId, PcUdpRoadState aState, PcUdpProxy::Kind aKind,
                          const PcUdpProxy::Socks5Info& aInfo) {
  RoadEntry entry;
  entry.mState = aState;
  if (aState == PcUdpRoadState::Declared) {
    entry.mKind = aKind;
    entry.mInfo = aInfo;
  }
  StaticMutexAutoLock lock(sRoadMutex);
  RoadTable& table = TheRoadTable();
  if (aForContext) {
    if (aState == PcUdpRoadState::Inherit) {
      table.mContexts.erase(aUserContextId);
    } else {
      table.mContexts[aUserContextId] = std::move(entry);
    }
  } else if (aState == PcUdpRoadState::Declared) {
    table.mLaunch = Some(std::move(entry));
  } else {
    table.mLaunch.reset();
  }
}

already_AddRefed<PcUdpProxy> StealthPcUdpRoadOf(uint32_t aUserContextId) {
  RoadEntry road;
  {
    StaticMutexAutoLock lock(sRoadMutex);
    const RoadTable& table = TheRoadTable();
    const auto own = table.mContexts.find(aUserContextId);
    if (own != table.mContexts.end()) {
      road = own->second;
    } else if (table.mLaunch.isSome()) {
      road = *table.mLaunch;
    }
  }
  if (road.mState != PcUdpRoadState::Declared) {
    return nullptr;
  }
  return PcUdpProxy::Known(road.mKind, road.mInfo);
}

void StealthPcUdpRoadForgetAllForTests() {
  StaticMutexAutoLock lock(sRoadMutex);
  TheRoadTable() = RoadTable();
}

RefPtr<GenericPromise> StealthPcUdpRoadDeclare(bool aForContext, uint32_t aUserContextId, bool aHasOwn, nsIProxyInfo* aProxy) {
  MOZ_ASSERT(NS_IsMainThread());
  // No record applies to the lookup: that is no proxy only when the session's proxy type is the engine's own. With another type (the
  // system's settings, a PAC, a manual list, WPAD) a proxy may apply that is no record of Juggler's, and only the lookup says which.
  PcUdpRoadState state = PcUdpRoadState::Inherit;
  if (aHasOwn) {
    state = (aProxy || StaticPrefs::network_proxy_type() == 0) ? PcUdpRoadState::Declared : PcUdpRoadState::Lookup;
  }
  // The kind is the one the lookup of a PeerConnection would have made of the same answer: the same function, the same nsIProxyInfo.
  PcUdpProxy::Socks5Info info;
  PcUdpProxy::Kind kind = PcUdpProxy::Kind::Resolving;
  if (state == PcUdpRoadState::Declared) {
    kind = PcUdpProxy::KindFor(NS_OK, aProxy, &info);
  }
  StealthPcUdpRoadKeep(aForContext, aUserContextId, state, kind, info);
  return GenericPromise::CreateAndResolve(true, __func__);
}

}  // namespace mozilla::net
