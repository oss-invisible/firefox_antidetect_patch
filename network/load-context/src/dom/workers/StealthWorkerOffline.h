/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_dom_StealthWorkerOffline_h
#define mozilla_dom_StealthWorkerOffline_h

#include "mozilla/dom/WorkerLoadInfo.h"
#include "mozilla/dom/WorkerPrivate.h"
#include "mozilla/net/StealthContextRequest.h"

namespace mozilla::dom {

// The workers of a context say the online state of their context, as its
// windows do. A window has it from BrowsingContext::ForceOffline, which a worker
// does not see: a worker takes it from the entry "<userContextId> !offline" of
// stealthfox.requests.containers, which Juggler writes for the same change. The
// workers of the browser keep the network's state.

// The state a top-level worker is born in, aOnLine being the network's. A nested
// worker takes its parent's.
inline bool StealthWorkerOnLine(const WorkerLoadInfo& aLoadInfo, bool aOnLine) {
  return aOnLine && !net::StealthIsOfAnOfflineContext(
                        aLoadInfo.mPrincipal,
                        aLoadInfo.mOriginAttributes.mUserContextId);
}

// Whether a top-level worker is told it is offline when the network's state is
// aIsOffline. One whose state does not change says nothing
// (WorkerPrivate::OfflineStatusChangeEventInternal).
inline bool StealthWorkerIsOffline(WorkerPrivate& aWorker, bool aIsOffline) {
  return aIsOffline || net::StealthIsOfAnOfflineContext(
                           aWorker.GetPrincipal(),
                           aWorker.GetOriginAttributes().mUserContextId);
}

}  // namespace mozilla::dom

#endif  // mozilla_dom_StealthWorkerOffline_h
