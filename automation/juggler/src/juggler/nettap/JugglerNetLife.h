/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include "mozilla/Maybe.h"
#include "nsError.h"
#include "nsString.h"

// The life of one request the tap takes, without XPCOM: which of its channels a call is about, what is said of the
// request and in which order, and when it ends. It is the part of NetworkRequest (NetworkObserver.js) that runs for a
// request no route holds. The adapter (nsJugglerNetTap.cpp) holds the channels, reads them and says the events.

namespace mozilla::juggler {

// One channel, as a request tells its channels apart: by the object while it lives, by the channel id after its end,
// when it holds no object. A channel that is not HTTP has no id: after the end they are all the same one.
struct NetChannelKey {
  const void* mObject = nullptr;  // the canonical nsISupports of the channel
  uint64_t mId = 0;
  bool mHttp = true;
};

enum class NetWhich : uint8_t {
  Current,   // the channel the request follows
  Hop,       // the one a redirect of it arrives on and no request adopted yet
  Replaced,  // the one an internal redirect replaced
  Foreign,   // none of them
};

enum class NetRedirect : uint8_t {
  Ignored,   // an internal redirect to a channel that is not HTTP
  Followed,  // a channel that is not HTTP: no request will follow it, what it says reaches this one
  Expected,  // the new channel reaches http-on-modify-request as the hop that follows this request
  Replaced,  // an internal redirect: the new channel takes the place of the current one
};

// What the tap puts on a channel at http-on-modify-request.
enum class NetWatch : uint8_t {
  None,       // nothing: JavaScript has the channel, or the shadow would not record it
  Callbacks,  // the callbacks only: a challenge is answered, everything else goes on as it was
  Record,     // the callbacks, the listener and the records
};

// Every channel that is not of the JavaScript road gets the callbacks, whether it has a page and a session or not: they
// answer the challenge of a proxy. A request is recorded when its page listens to the network, and a document always,
// for the navigation. In shadow mode JavaScript has its own callbacks on every channel, and everything is recorded.
constexpr NetWatch NetWatchFor(bool aShadow, bool aJavaScriptRoad, bool aHasSession, bool aEvents,
                               bool aDocument) {
  if (aJavaScriptRoad) {
    return NetWatch::None;
  }
  if (aHasSession && (aShadow || aEvents || aDocument)) {
    return NetWatch::Record;
  }
  return aShadow ? NetWatch::None : NetWatch::Callbacks;
}

// What is remembered of a request of a page that does not listen: enough to say it later, if somebody asks. The adapter
// keeps the channel, which is read only then.
struct NetQuiet {
  explicit NetQuiet(uint64_t aChannelId) { mRequestId.AppendInt(aChannelId); }

  void Responded(bool aFromCache) {
    if (!mResponded) {
      mResponded = true;
      mFromCache = aFromCache;
    }
  }
  void Stopped(nsresult aStatus) {
    mOver = true;
    mStatus = aStatus;
  }
  // An internal redirect: the new channel takes the place of the current one, and nothing answered it yet.
  void Replaced() { mResponded = false; }
  // The redirect reached the channel with this id: this request is over, as a hop, and the one returned continues it.
  NetQuiet Hop(uint64_t aChannelId);

  nsCString mRequestId;
  nsCString mRedirectedFrom;
  uint32_t mRedirectIndex = 0;
  nsresult mStatus = NS_OK;  // of its stop
  bool mResponded = false;
  bool mFromCache = false;
  bool mFromServiceWorker = false;
  bool mUpgraded = false;  // an upgrade to HTTPS by HSTS leaves it: a 307 is said
  bool mLeft = false;      // a redirect left it
  bool mOver = false;
};

// What a request asks of its adapter.
class NetLifeSink {
 public:
  virtual void SayRequest() = 0;
  // aStatus and aStatusText replace what the channel says (the 307 of an upgrade to HTTPS).
  virtual void SayResponse(bool aFromCache, const Maybe<uint32_t>& aStatus, const char* aStatusText) = 0;
  // aResponseSaid: the response was said on the current channel, so its responseEndTime is asked; else it is 0.
  virtual void SayFinished(bool aResponseSaid) = 0;
  virtual void SayFailed(nsresult aStatus) = 0;
  // The body of the current channel is complete.
  virtual void StoreBody() = 0;
  // The last channel stopped: the listener and the callbacks of this request and of those it followed are dropped.
  virtual void LetGo() = 0;
  // The request ended: it goes out of the tables and drops its channels.
  virtual void Ended() = 0;
};

class NetLife {
 public:
  NetLife(NetLifeSink& aSink, const NetChannelKey& aChannel);

  const nsCString& RequestId() const { return mRequestId; }
  const nsCString& RedirectedFrom() const { return mRedirectedFrom; }  // empty: it follows no request
  bool FromServiceWorker() const { return mFromServiceWorker; }

  // This request continues aFrom on a new channel: aFrom finishes, as a hop, before this one takes its place.
  void Follow(NetLife& aFrom);

  // The request was not observed when it started: it takes what was remembered of it and says it, in the order it
  // happened. One that is over ends here; one on its way goes on as any other.
  void Replay(const NetQuiet& aQuiet);

  NetWhich Which(const NetChannelKey& aChannel) const;

  // The request and its response are said once each, the request first.
  void SayRequest();
  void SayResponse(bool aFromCache, const Maybe<uint32_t>& aStatus = Nothing(), const char* aStatusText = nullptr);

  // onStopRequest of a channel of this request, after its listener was told.
  void Stopped(NetWhich aWhich, nsresult aStatus);

  // A redirect of the current channel to aNew.
  NetRedirect Redirect(const NetChannelKey& aNew, bool aInternal, bool aUpgrade);
  // The replacement of an internal redirect reached http-on-modify-request. True: it is the one the tap reset an
  // interception to, and the extra headers are set on it again.
  bool ReplacementStarted();

  // shouldPrepareForIntercept: the controller behind the request (a service worker) takes the channel.
  void ServiceWorkerTakes() { mYield = true; }
  // channelIntercepted. True: hand the channel to the service worker. False: the request is said, the adapter resets the
  // interception.
  bool Intercepted(bool aHasServiceWorker);
  // service-worker-synthesized-response of the channel with this id.
  void ServiceWorkerAnswered(uint64_t aChannelId);

  // The page of the request is gone: it ends, and nothing is said.
  void EndWithPage();

  // Whether a route set while this request was on its way may still take it: nothing of it was said yet and no redirect
  // led to it.
  bool CanBeHandedOver() const {
    return !mSentOnRequest && mRedirectedFrom.IsEmpty() && !mOver;
  }

 private:
  void Finish(bool aHop);
  void Fail(nsresult aStatus);
  bool Is(const Maybe<NetChannelKey>& aMine, const NetChannelKey& aChannel) const;

  NetLifeSink& mSink;
  Maybe<NetChannelKey> mCurrent;
  Maybe<NetChannelKey> mHop;
  Maybe<NetChannelKey> mReplaced;
  nsCString mRequestId;
  nsCString mRedirectedFrom;
  uint32_t mRedirectIndex = 0;
  bool mSentOnRequest = false;
  bool mSentOnResponse = false;
  bool mStartUnsaid = true;
  bool mOver = false;
  bool mResponseOnChannel = false;
  bool mReplacementPending = false;
  bool mResumePending = false;
  bool mYield = false;
  bool mFromServiceWorker = false;
};

}  // namespace mozilla::juggler
