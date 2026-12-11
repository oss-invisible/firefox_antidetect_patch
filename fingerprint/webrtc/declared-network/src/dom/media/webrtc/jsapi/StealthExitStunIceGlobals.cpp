/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): see StealthExitStun.h. This unit makes the ICE globals of a process by Mozilla's own
 * path (a MediaTransportHandler). It lives in jsapi because it is the only unit of the exit observation that touches
 * MediaTransportHandler, whose header needs libwebrtc's headers, and only jsapi's build sees libwebrtc. The transport sources
 * (StealthExitStun.cpp, StealthExitStunIpc.cpp) call it through the declaration in StealthExitStun.h. */

#include <functional>
#include <utility>

#include "MediaTransportHandler.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/StaticPtr.h"
#include "nsCOMPtr.h"
#include "nsIEventTarget.h"
#include "nsNetCID.h"
#include "nsServiceManagerUtils.h"
#include "nsThreadUtils.h"
#include "transport/StealthExitStun.h"

namespace mozilla {

void StealthExitStunWhenIceIsReady(std::function<void()>&& aOnSts) {
  (void)NS_DispatchToMainThread(NS_NewRunnableFunction("StealthExitStunIceGlobals", [onSts = std::move(aOnSts)] {
    // The ICE globals of a process (nICEr's registry and crypto) are made by Mozilla's own path: the init of a transport handler
    // (MediaTransportImplNicer::Init, jsapi/MediaTransportHandler.cpp) dispatches InitMain to the main thread (:761), InitMain
    // dispatches InitSts to the socket transport service (:827), and InitSts calls NrIceCtx::InitializeGlobals with the configuration
    // of the prefs (:848). One handler is kept for the life of the process; it holds no ICE context until a PeerConnection asks.
    static StaticRefPtr<MediaTransportHandler> sHandler;
    if (!sHandler) {
      sHandler = MediaTransportHandler::Create();
      ClearOnShutdown(&sHandler);
    }
    // This task is running, so InitMain (queued by Create above, or long ago) is queued behind it on the main thread; the task queued
    // now runs after InitMain, and what it dispatches to the socket transport service goes behind InitSts, in the order of the queue.
    (void)NS_DispatchToMainThread(NS_NewRunnableFunction("StealthExitStunAfterInit", [onSts] {
      nsCOMPtr<nsIEventTarget> sts = do_GetService(NS_SOCKETTRANSPORTSERVICE_CONTRACTID);
      if (sts) {
        (void)sts->Dispatch(NS_NewRunnableFunction("StealthExitStunBegin", [onSts] { onSts(); }), NS_DISPATCH_NORMAL);
      }
    }));
  }));
}

}  // namespace mozilla
