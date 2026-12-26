/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_dom_StealthSpeechRoad_h
#define mozilla_dom_StealthSpeechRoad_h

// The speech model of SpeechRecognition with a context that has a road of its
// own. The two requests a page can make Firefox send for a model carry no
// context and would go on the road of the session: the HEAD to the catalog that
// answers available(), and the download install() and start() ask for after a
// consent. While such a context exists, neither leaves:
//  - available() is answered by the parent, with the answer the catalog gives
//    for a model it has, after the declared time;
//  - no model is downloaded for such a context: the consent stands as in the
//    retail, "Cancel" answers as Mozilla's code does, and "Allow" leaves the
//    promise of the page pending.
// With no such context (no proxy, or the one of the session only) Mozilla's own
// code runs.
// Header-only: the includers are HWInferenceParent.cpp and
// SpeechModelDownloadPermissionRequest.cpp. Main thread of the parent.

#include <functional>
#include <stdint.h>
#include <utility>
#include <vector>

#include "../../../../netwerk/base/StealthRoute.h"
#include "StealthDeclaredTimes.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/StaticPrefs_network.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "mozilla/StaticPtr.h"
#include "nsString.h"

namespace mozilla::dom {

// When the answer of the catalog to a call made now is due: the declared time of
// a call that sets up the connection, or of one that finds it open. The
// connection is closed after the idle time of an HTTP/2 connection.
inline TimeStamp StealthDeclaredAvailableDue() {
  nsAutoCString text;
  {
    auto lock = StaticPrefs::zoom_stealth_speech_available_ms();
    text = *lock;
  }
  static StealthDeclaredTimesClock clock;
  return StealthDeclaredDue(
      clock, StaticPrefs::zoom_stealth_speech_available_first_ms(), text,
      static_cast<uint32_t>(StaticPrefs::network_http_http2_timeout()) * 1000);
}

// RecvIsModelAvailable for an id the resolver knows: true when the answer is
// taken over here. The request carries no context, so one context with a road of
// its own is enough.
template <typename Resolver>
bool StealthAnswerAvailableBehindARoad(Resolver& aResolver) {
  if (!net::StealthSomeContextHasItsOwnRoad(net::StealthDeclaredRoads())) {
    return false;
  }
  StealthAnswerWhenDue(
      StealthDeclaredAvailableDue(), "HWInferenceParent::DeclaredAvailableTime",
      [resolver = std::move(aResolver)]() { resolver(true); });
  return true;
}

// The answer of a download consent of the context aUserContextId. For a context
// with a road of its own "Allow" is not passed on, and the function is kept: the
// authorization destroyed unanswered refuses the install() at once.
inline std::function<void(bool)> StealthNoDownloadBehindARoad(
    std::function<void(bool)>&& aResolve, uint32_t aUserContextId) {
  if (!net::StealthContextHasItsOwnRoad(net::StealthDeclaredRoads(),
                                        aUserContextId)) {
    return std::move(aResolve);
  }
  return [resolve = std::move(aResolve)](bool aAllow) {
    if (!aAllow) {
      resolve(false);
      return;
    }
    static StaticAutoPtr<std::vector<std::function<void(bool)>>> sKept;
    if (!sKept) {
      sKept = new std::vector<std::function<void(bool)>>();
      ClearOnShutdown(&sKept);
    }
    sKept->push_back(resolve);
  };
}

}  // namespace mozilla::dom

#endif  // mozilla_dom_StealthSpeechRoad_h
