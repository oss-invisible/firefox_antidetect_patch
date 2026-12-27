/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "JugglerNetLife.h"

namespace mozilla::juggler {

NetLife::NetLife(NetLifeSink& aSink, const NetChannelKey& aChannel) : mSink(aSink), mCurrent(Some(aChannel)) {
  mRequestId.AppendInt(aChannel.mId);
}

void NetLife::Follow(NetLife& aFrom) {
  mRedirectIndex = aFrom.mRedirectIndex + 1;
  mRedirectedFrom = aFrom.mRequestId;
  mRequestId.AppendLiteral("-redirect");
  mRequestId.AppendInt(mRedirectIndex);
  // The listener is inherited, so the stop of the request that is left could only come after the last redirect.
  aFrom.Finish(true);
}

NetQuiet NetQuiet::Hop(uint64_t aChannelId) {
  mLeft = true;
  mOver = true;
  NetQuiet next(aChannelId);
  next.mRedirectIndex = mRedirectIndex + 1;
  next.mRedirectedFrom = mRequestId;
  next.mRequestId.AppendLiteral("-redirect");
  next.mRequestId.AppendInt(next.mRedirectIndex);
  return next;
}

void NetLife::Replay(const NetQuiet& aQuiet) {
  mRequestId = aQuiet.mRequestId;
  mRedirectedFrom = aQuiet.mRedirectedFrom;
  mRedirectIndex = aQuiet.mRedirectIndex;
  mFromServiceWorker = aQuiet.mFromServiceWorker;
  SayRequest();
  if (aQuiet.mUpgraded) {
    SayResponse(false, Some(307u), "Temporary Redirect");
  } else if (aQuiet.mResponded) {
    SayResponse(aQuiet.mFromCache);
  }
  if (!aQuiet.mOver) {
    return;
  }
  if (aQuiet.mLeft) {
    Finish(true);
  } else {
    Stopped(NetWhich::Current, aQuiet.mStatus);
  }
}

bool NetLife::Is(const Maybe<NetChannelKey>& aMine, const NetChannelKey& aChannel) const {
  if (!aMine) {
    return false;
  }
  if (!mOver) {
    return aMine->mObject == aChannel.mObject;
  }
  return aMine->mHttp == aChannel.mHttp && (!aChannel.mHttp || aMine->mId == aChannel.mId);
}

NetWhich NetLife::Which(const NetChannelKey& aChannel) const {
  if (Is(mCurrent, aChannel)) {
    return NetWhich::Current;
  }
  if (Is(mHop, aChannel)) {
    return NetWhich::Hop;
  }
  if (Is(mReplaced, aChannel)) {
    return NetWhich::Replaced;
  }
  return NetWhich::Foreign;
}

void NetLife::SayRequest() {
  if (mSentOnRequest) {
    return;
  }
  mSentOnRequest = true;
  // A request that ended is not announced after its end: the client would wait for an end that was said.
  if (mOver) {
    return;
  }
  mStartUnsaid = false;
  mSink.SayRequest();
}

void NetLife::SayResponse(bool aFromCache, const Maybe<uint32_t>& aStatus, const char* aStatusText) {
  // An internal redirect brings a response before any start was told.
  SayRequest();
  if (mSentOnResponse) {
    return;
  }
  mSentOnResponse = true;
  if (mOver) {
    return;
  }
  mResponseOnChannel = true;
  mSink.SayResponse(aFromCache, aStatus, aStatusText);
}

void NetLife::Finish(bool aHop) {
  if (mOver) {
    return;
  }
  mOver = true;
  // A hop with no response at all says nothing: the request that follows is the one the client hears of.
  if (!mStartUnsaid && (mResponseOnChannel || !aHop)) {
    mSink.SayFinished(mResponseOnChannel);
  }
  mSink.Ended();
}

void NetLife::Fail(nsresult aStatus) {
  if (mOver) {
    return;
  }
  mOver = true;
  if (!mStartUnsaid) {
    mSink.SayFailed(aStatus);
  }
  mSink.Ended();
}

void NetLife::EndWithPage() {
  if (mOver) {
    return;
  }
  mOver = true;
  mSink.Ended();
}

void NetLife::Stopped(NetWhich aWhich, nsresult aStatus) {
  switch (aWhich) {
    case NetWhich::Foreign:
      return;
    case NetWhich::Hop:
      // The channel the redirect arrives on stopped before anyone adopted it (it died, or it is not HTTP): nothing else
      // ends this request.
      if (aStatus == NS_OK) {
        Finish(false);
      } else {
        Fail(aStatus);
      }
      mSink.LetGo();
      return;
    case NetWhich::Replaced:
      // Cancelled before the replacement started: the replacement never does, and nothing else ends the request.
      if (aStatus != NS_OK && (mReplacementPending || mResumePending)) {
        Fail(aStatus);
      }
      return;
    case NetWhich::Current:
      break;
  }
  if (!mOver) {
    if (aStatus == NS_OK) {
      SayResponse(false);
      mSink.StoreBody();
      Finish(false);
    } else {
      // A synthesized answer with an error status and no body is refused before its first byte (nsURILoader): neither
      // a datum nor a clean stop came to tell it, and the answer was given all the same.
      if (mFromServiceWorker &&
          (aStatus == NS_ERROR_NET_EMPTY_RESPONSE || aStatus == NS_ERROR_NET_ERROR_RESPONSE)) {
        SayResponse(false);
      }
      Fail(aStatus);
    }
  }
  mSink.LetGo();
}

NetRedirect NetLife::Redirect(const NetChannelKey& aNew, bool aInternal, bool aUpgrade) {
  if (!aNew.mHttp) {
    if (aInternal) {
      return NetRedirect::Ignored;
    }
    mHop = Some(aNew);
    return NetRedirect::Followed;
  }
  if (aInternal) {
    mReplaced = mCurrent;
    mCurrent = Some(aNew);
    mResponseOnChannel = false;
    mReplacementPending = true;
    return NetRedirect::Replaced;
  }
  if (aUpgrade) {
    // An upgrade to HTTPS by HSTS cancels the request and sends an equal one: a 307 is said, as Chromium does.
    SayResponse(false, Some(307u), "Temporary Redirect");
  }
  mHop = Some(aNew);
  return NetRedirect::Expected;
}

bool NetLife::ReplacementStarted() {
  mReplacementPending = false;
  bool resumed = mResumePending;
  mResumePending = false;
  return resumed;
}

bool NetLife::Intercepted(bool aHasServiceWorker) {
  bool pass = mYield && aHasServiceWorker;
  // Cleared first: after the service worker the channel comes back to be reset.
  mYield = false;
  if (!pass) {
    SayRequest();
    mResumePending = true;
  }
  return pass;
}

void NetLife::ServiceWorkerAnswered(uint64_t aChannelId) {
  // The id of a hop has a suffix: only a request that follows none is marked, as NetworkObserver.js does.
  nsAutoCString id;
  id.AppendInt(aChannelId);
  if (mRequestId.Equals(id)) {
    mFromServiceWorker = true;
  }
}

}  // namespace mozilla::juggler
