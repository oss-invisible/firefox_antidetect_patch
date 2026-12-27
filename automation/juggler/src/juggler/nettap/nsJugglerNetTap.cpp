/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The XPCOM side of the tap: the observers, the listener and the callbacks it puts on a channel, the redirect sink, the
// tables of the pages. What a request says and when it ends is decided by NetLife (JugglerNetLife.h); this file reads the
// channels and does what it asks.

#include "nsJugglerNetTap.h"

#include <string.h>

#include <algorithm>

#include "JugglerNetLife.h"
#include "JugglerNetRecord.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Services.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/TimeStamp.h"
#include "mozilla/dom/BrowsingContext.h"
#include "nsHashKeys.h"
#include "nsIAsyncVerifyRedirectCallback.h"
#include "nsIAuthPrompt.h"
#include "nsIAuthPrompt2.h"
#include "nsIAuthPromptProvider.h"
#include "nsICategoryManager.h"
#include "nsIChannel.h"
#include "nsIChannelEventSink.h"
#include "nsIContentPolicy.h"
#include "nsIEncodedChannel.h"
#include "nsIFile.h"
#include "nsIHttpChannel.h"
#include "nsIHttpChannelInternal.h"
#include "nsIHttpHeaderVisitor.h"
#include "nsIInputStream.h"
#include "nsIInterfaceRequestor.h"
#include "nsIInterfaceRequestorUtils.h"
#include "nsILoadInfo.h"
#include "nsIMultiPartChannel.h"
#include "nsINetworkInterceptController.h"
#include "nsIObserver.h"
#include "nsIObserverService.h"
#include "nsIStreamListener.h"
#include "nsIStringEnumerator.h"
#include "nsITimedChannel.h"
#include "nsITraceableChannel.h"
#include "nsITransportSecurityInfo.h"
#include "nsIURI.h"
#include "nsIUploadChannel.h"
#include "nsJugglerBodyTee.h"
#include "nsNetCID.h"
#include "nsQueryObject.h"
#include "nsRemoteDebuggingPipe.h"
#include "nsServiceManagerUtils.h"
#include "nsStreamUtils.h"
#include "nsTHashMap.h"
#include "nsTHashSet.h"
#include "nsTHashtable.h"
#include "nsXPCOM.h"
#include "nsXPCOMCID.h"

namespace mozilla::juggler {

namespace {

constexpr char kTapContractId[] = "@mozilla.org/juggler/nettap;1";

// The finished bodies that wait before the client is asked to take them.
constexpr uint64_t kBodiesReadyBytes = 25 * 1024 * 1024;
constexpr size_t kBodiesReadyCount = 256;
// The finished requests a page that does not listen remembers: as many as page.requests() of the client lists.
constexpr uint32_t kQuietKept = 500;

const char* const kTapTopics[] = {
    "http-on-modify-request",
    "http-on-examine-response",
    "http-on-examine-cached-response",
    "http-on-examine-merged-response",
    "service-worker-synthesized-response",
    "http-on-stop-request",
};

uint64_t TapChannelId(nsISupports* aChannel) {
  nsCOMPtr<nsIIdentChannel> identified = do_QueryInterface(aChannel);
  uint64_t id = 0;
  if (!identified || NS_FAILED(identified->GetChannelId(&id))) {
    return 0;
  }
  return id;
}

// The canonical nsISupports of a channel, whatever interface it is seen through. Not owned: the caller holds the channel.
nsISupports* TapObject(nsISupports* aChannel) {
  nsCOMPtr<nsISupports> canonical = do_QueryInterface(aChannel);
  return canonical.get();
}

NetChannelKey TapKey(nsISupports* aChannel) {
  nsCOMPtr<nsIHttpChannel> http = do_QueryInterface(aChannel);
  return NetChannelKey{TapObject(aChannel), TapChannelId(aChannel), !!http};
}

// The page of a request the parent makes for it (a fetch with keepalive) is in associatedBrowsingContext only.
already_AddRefed<dom::BrowsingContext> TapContext(nsILoadInfo* aLoadInfo) {
  RefPtr<dom::BrowsingContext> context = aLoadInfo->GetFrameBrowsingContext();
  if (!context) {
    context = aLoadInfo->GetAssociatedBrowsingContext();
  }
  if (!context) {
    context = aLoadInfo->GetBrowsingContext();
  }
  return context.forget();
}

// browsingContextToFrameId of Helper.js; empty without a context.
nsCString TapFrameId(dom::BrowsingContext* aContext) {
  nsCString id;
  if (!aContext) {
    return id;
  }
  if (aContext->GetParent()) {
    id.AppendLiteral("subframe-");
    id.AppendInt(aContext->Id());
  } else {
    id.AppendLiteral("mainframe-");
    id.AppendInt(aContext->BrowserId());
  }
  return id;
}

// causeTypeToString of NetworkObserver.js; no type at all reads as TYPE_OTHER there.
nsCString TapCauseName(const nsTArray<nsCString>& aNames, uint32_t aType) {
  if (!aType) {
    aType = nsIContentPolicy::TYPE_OTHER;
  }
  if (aType < aNames.Length() && !aNames[aType].IsEmpty()) {
    return aNames[aType];
  }
  return nsCString("TYPE_OTHER");
}

// appendExtraHTTPHeaders of NetworkObserver.js: name, value, name, value.
void TapSetHeaders(nsIHttpChannel* aChannel, const nsTArray<nsCString>& aNamesAndValues) {
  for (size_t i = 0; i + 1 < aNamesAndValues.Length(); i += 2) {
    if (NS_FAILED(aChannel->SetRequestHeader(aNamesAndValues[i], aNamesAndValues[i + 1], false))) {
      break;
    }
  }
}

class TapHeaderCollector final : public nsIHttpHeaderVisitor {
 public:
  NS_DECL_ISUPPORTS

  explicit TapHeaderCollector(nsTArray<NetHeader>& aHeaders) : mHeaders(aHeaders) {}

  NS_IMETHOD VisitHeader(const nsACString& aName, const nsACString& aValue) override {
    mHeaders.AppendElement(NetHeader{nsCString(aName), nsCString(aValue)});
    return NS_OK;
  }

 private:
  ~TapHeaderCollector() = default;

  nsTArray<NetHeader>& mHeaders;  // the visit is over before they go
};

NS_IMPL_ISUPPORTS(TapHeaderCollector, nsIHttpHeaderVisitor)

// The challenge of a 401 or of a 407, handed to JavaScript (nsIAuthPrompt2 and nsIAuthPromptProvider).
nsresult TapAnswerChallenge(nsIChannel* aChannel, nsIInterfaceRequestor* aPrevious, const nsIID& aIID, void** aResult);

#define TAP_CALLBACKS_IID                            \
  {                                                  \
    0x7c1a5e0b, 0x2b54, 0x4e43, {                    \
      0x9d, 0x0a, 0x61, 0x3f, 0x5e, 0x1b, 0x88, 0x24 \
    }                                                \
  }

// The callbacks of a channel nothing is recorded of: a challenge is answered, everything else goes on to the ones it had.
class TapCallbacks final : public nsIInterfaceRequestor {
 public:
  NS_INLINE_DECL_STATIC_IID(TAP_CALLBACKS_IID)
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIINTERFACEREQUESTOR

  TapCallbacks(nsIChannel* aChannel, nsIInterfaceRequestor* aPrevious) : mChannel(aChannel), mPrevious(aPrevious) {}

  nsIInterfaceRequestor* Previous() const { return mPrevious; }
  bool IsFor(nsIChannel* aChannel) const { return mChannel == aChannel; }

 private:
  ~TapCallbacks() = default;

  // The channel holds these callbacks and drops them after its stop (HttpBaseChannel::ReleaseListeners).
  nsCOMPtr<nsIChannel> mChannel;
  nsCOMPtr<nsIInterfaceRequestor> mPrevious;
};

NS_IMPL_ADDREF(TapCallbacks)
NS_IMPL_RELEASE(TapCallbacks)
NS_INTERFACE_MAP_BEGIN(TapCallbacks)
  NS_INTERFACE_MAP_ENTRY(nsIInterfaceRequestor)
  NS_INTERFACE_MAP_ENTRY_AMBIGUOUS(nsISupports, nsIInterfaceRequestor)
  NS_INTERFACE_MAP_ENTRY_CONCRETE(TapCallbacks)
NS_INTERFACE_MAP_END

NS_IMETHODIMP
TapCallbacks::GetInterface(const nsIID& aIID, void** aResult) {
  if (aIID.Equals(NS_GET_IID(nsIAuthPrompt2)) || aIID.Equals(NS_GET_IID(nsIAuthPromptProvider))) {
    return TapAnswerChallenge(mChannel, mPrevious, aIID, aResult);
  }
  // nsIAuthPrompt is refused, so that nsIAuthPrompt2 is used.
  if (aIID.Equals(NS_GET_IID(nsIAuthPrompt)) || !mPrevious) {
    return NS_ERROR_NO_INTERFACE;
  }
  return mPrevious->GetInterface(aIID, aResult);
}

// A finished body, as the client takes it.
class TapBody final : public nsIJugglerNetBody {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERNETBODY

  nsCString mRequestId;
  nsString mDirectory;  // empty without a copy
  nsString mPath;       // empty without a copy
  RefPtr<JugglerBodyCopy> mCopy;
  uint64_t mSize = 0;
  nsCString mContentEncoding;
  bool mLost = false;
  bool mNotKept = false;  // nobody listened for it when it arrived

 private:
  ~TapBody() = default;
};

NS_IMPL_ISUPPORTS(TapBody, nsIJugglerNetBody)

NS_IMETHODIMP
TapBody::GetRequestId(nsACString& aRequestId) {
  aRequestId = mRequestId;
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetDirectory(nsAString& aDirectory) {
  aDirectory = mDirectory;
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetPath(nsAString& aPath) {
  aPath = mPath;
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetCopy(nsIJugglerBodyCopy** aCopy) {
  *aCopy = do_AddRef(mCopy).take();
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetSize(uint64_t* aSize) {
  *aSize = mSize;
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetContentEncoding(nsACString& aContentEncoding) {
  aContentEncoding = mContentEncoding;
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetLost(bool* aLost) {
  *aLost = mLost;
  return NS_OK;
}

NS_IMETHODIMP
TapBody::GetNotKept(bool* aNotKept) {
  *aNotKept = mNotKept;
  return NS_OK;
}

// NetworkRequest of NetworkObserver.js for a request no route holds.
class TapRequest final : public nsIStreamListener,
                         public nsIInterfaceRequestor,
                         public nsINetworkInterceptController,
                         public nsIMultiPartChannelListener,
                         public NetLifeSink {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER
  NS_DECL_NSIINTERFACEREQUESTOR
  NS_DECL_NSINETWORKINTERCEPTCONTROLLER
  NS_DECL_NSIMULTIPARTCHANNELLISTENER

  TapRequest(nsIHttpChannel* aChannel, uint64_t aBrowserId, TapRequest* aFollowed)
      : mLife(*this, TapKey(aChannel)),
        mKey(TapObject(aChannel)),
        mChannel(aChannel),
        mFollowed(aFollowed),
        mBrowserId(aBrowserId) {}

  // NetLifeSink
  void SayRequest() override;
  void SayResponse(bool aFromCache, const Maybe<uint32_t>& aStatus, const char* aStatusText) override;
  void SayFinished(bool aResponseSaid) override;
  void SayFailed(nsresult aStatus) override;
  void StoreBody() override;
  void LetGo() override;
  void Ended() override;

  // A redirect of the current channel, from the redirect sink.
  void Redirected(nsIChannel* aNew, bool aInternal, bool aUpgrade);

  NetLife mLife;
  nsISupports* mKey;                             // the canonical pointer of mChannel: the key in the table, not owned
  nsCOMPtr<nsIHttpChannel> mChannel;             // the current one; none after the end
  nsCOMPtr<nsIChannel> mHopChannel;              // held so that its pointer stays its own
  nsCOMPtr<nsIHttpChannel> mReplacedChannel;     // the same
  nsCOMPtr<nsIStreamListener> mOriginal;         // the listener inherited
  nsCOMPtr<nsIStreamListener> mLastPartListener; // a multipart document with no part: its onAfterLastPart comes last
  nsCOMPtr<nsIInterfaceRequestor> mPreviousCallbacks;
  RefPtr<TapRequest> mFollowed;                  // the request this one continues, until the last stop
  const uint64_t mBrowserId;
  nsCString mSessionId;
  nsCString mFrameId;
  bool mHandedOver = false;  // a route took it in flight: only what is forwarded is left
  // The level of observation. A request without the listener ends at http-on-stop-request.
  bool mListening = false;
  bool mReplaying = false;   // what it says now already happened, before anybody listened
  bool mSendDirect = false;  // it was over by then: it is in no table and waits for no queue of a frame
  bool mKeepBody = false;
  bool mMissed = false;  // some of the body may have gone by before the listener was on the channel
  // The body: the folder of the page and the size over which none is kept, then the copy being made.
  nsString mBodiesDir;
  uint64_t mMaxBodyBytes = 0;

 private:
  ~TapRequest() = default;

  NetWhich WhichChannel(nsIRequest* aRequest, bool* aPart);
  bool HandOver(nsIURI* aURI, nsIChannel* aChannel, bool* aResult);
  void Say(NetFields&& aFields);
  nsresult KeepChunk(nsIRequest* aRequest, nsIInputStream* aStream, uint64_t aOffset, uint32_t aCount, bool aPart);
  nsresult OpenBody();
  void GiveUpBody();

  RefPtr<JugglerBodyCopy> mBodyCopy;
  nsString mBodyPath;

 public:
  uint64_t mBodyBytes = 0;  // of the body that passed the listener

 private:
  bool mBodyGivenUp = false;  // no copy from here on
  bool mBodyLost = false;     // the body was there and could not be kept
};

struct TapSession {
  nsCString mSessionId;
  nsString mBodiesDir;
  uint64_t mMaxBodyBytes = 0;
  nsTHashSet<nsCString> mOpenFrames;
  // The finished bodies the client has not taken, in the order of the ends of their requests.
  nsTArray<RefPtr<nsIJugglerNetBody>> mBodies;
  uint64_t mWaitingBytes = 0;
  bool mBodiesSaid = false;  // bodiesReady was said and nothing was taken since
};

// What is remembered of a request of a page that does not listen (NetQuiet), with the channel it is read from if
// somebody asks for it.
struct TapQuiet {
  TapQuiet(nsIHttpChannel* aChannel, NetQuiet&& aQuiet, const nsACString& aFrameId)
      : mChannel(aChannel), mKey(TapObject(aChannel)), mQuiet(std::move(aQuiet)), mFrameId(aFrameId) {}

  nsCOMPtr<nsIHttpChannel> mChannel;
  nsISupports* mKey;          // the canonical pointer of mChannel, not owned
  nsCOMPtr<nsIChannel> mHop;  // the channel a redirect goes on, until it reaches http-on-modify-request
  nsISupports* mHopKey = nullptr;
  NetQuiet mQuiet;
  nsCString mFrameId;
  TimeStamp mStart = TimeStamp::Now();
  TimeStamp mEnd;  // null while it runs
};

struct TapPage {
  Maybe<TapSession> mSession;
  nsTArray<nsCString> mExtraHeaders;
  bool mJavaScript = false;
  bool mWroteBodies = false;  // a file was opened in the folder of the bodies
  // The level of observation: whether the client listens to the requests of the page, and to their bodies.
  bool mEvents = false;
  bool mBodies = false;
  // The requests of a page that does not listen, in the order of their starts.
  nsTArray<TapQuiet> mQuiet;
  uint32_t mQuietOver = 0;   // how many of them are over
  TimeStamp mDocumentEnd;    // when the last document of the page finished; null while it runs

  // The request at aAt is over. The oldest one over goes when there are too many.
  void QuietEnded(size_t aAt);
  // The longest the page went without a request since its last document finished, in milliseconds.
  uint32_t LongestQuietMs() const;
};

void TapPage::QuietEnded(size_t aAt) {
  mQuiet[aAt].mEnd = TimeStamp::Now();
  if (++mQuietOver <= kQuietKept) {
    return;
  }
  for (size_t i = 0; i < mQuiet.Length(); ++i) {
    if (mQuiet[i].mQuiet.mOver) {
      // No quiet is looked for before the end of a request that is forgotten.
      if (!mDocumentEnd.IsNull() && mQuiet[i].mEnd > mDocumentEnd) {
        mDocumentEnd = mQuiet[i].mEnd;
      }
      mQuiet.RemoveElementAt(i);
      --mQuietOver;
      return;
    }
  }
}

uint32_t TapPage::LongestQuietMs() const {
  if (mDocumentEnd.IsNull()) {
    return 0;
  }
  TimeStamp now = TimeStamp::Now();
  TimeStamp busyUntil = mDocumentEnd;
  TimeDuration longest;
  for (const TapQuiet& kept : mQuiet) {
    if (kept.mStart > busyUntil) {
      longest = std::max(longest, kept.mStart - busyUntil);
    }
    TimeStamp end = kept.mQuiet.mOver ? kept.mEnd : now;
    if (end > busyUntil) {
      busyUntil = end;
    }
  }
  longest = std::max(longest, now - busyUntil);
  return static_cast<uint32_t>(longest.ToMilliseconds());
}

class NetTap final : public nsIJugglerNetTap, public nsIObserver, public nsIChannelEventSink {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERNETTAP
  NS_DECL_NSIOBSERVER
  NS_DECL_NSICHANNELEVENTSINK

  void Modify(nsIHttpChannel* aChannel);
  void Open(nsIHttpChannel* aChannel, TapRequest* aFollowed);
  void Response(nsIHttpChannel* aChannel, bool aFromCache);
  // The stop of every channel, whoever listens.
  void Stopped(nsIHttpChannel* aChannel);
  // A request of a page that does not listen starts on this channel, or goes on on it.
  void Keep(TapPage& aPage, nsIHttpChannel* aChannel, const nsACString& aFrameId);
  // The page that remembers the request of this channel, not over, and its place; nullptr when none does.
  TapPage* QuietOf(const nsISupports* aKey, size_t* aAt);
  // What the page did not listen to is said: the past as it was, and the requests on their way get a listener.
  void Drain(uint64_t aBrowserId);
  void ServiceWorkerAnswered(nsIHttpChannel* aChannel);
  void Redirect(nsIChannel* aOld, nsIChannel* aNew, uint32_t aFlags);
  // A route or blocked service workers, of the page or of its context.
  bool ScriptRoad(nsILoadInfo* aLoadInfo, uint64_t aBrowserId);
  void Emit(uint64_t aBrowserId, const nsACString& aFrameId, JugglerNetRecord* aRecord);
  void ErrorText(nsresult aStatus, nsACString& aText);
  void Forget(TapRequest* aRequest);
  // The page of the browser, or null; and its session, or null.
  TapPage* PageOf(uint64_t aBrowserId) { return mPages.Lookup(aBrowserId).DataPtrOrNull(); }
  TapSession* SessionOf(uint64_t aBrowserId) {
    TapPage* page = PageOf(aBrowserId);
    return page && page->mSession ? page->mSession.ptr() : nullptr;
  }
  // The requests of a page, or all of them, end without a word.
  void EndRequests(const Maybe<uint64_t>& aBrowserId);

  bool mStarted = false;
  bool mShadow = false;
  nsCOMPtr<nsIJugglerNetTapClient> mClient;
  nsTArray<nsCString> mContentTypeNames;
  nsTArray<nsCString> mTlsVersionNames;
  nsTHashMap<nsUint64HashKey, TapPage> mPages;
  nsTHashMap<nsPtrHashKey<nsISupports>, RefPtr<TapRequest>> mRequests;  // by their current channel
  nsTHashMap<nsUint64HashKey, RefPtr<TapRequest>> mExpected;            // by the id of the hop that follows them
  nsTHashtable<nsISupportsHashKey> mOwned;                              // the channels JavaScript follows
  nsTHashSet<uint64_t> mScriptHops;                                     // the hops of those, not arrived yet
  nsTHashSet<uint64_t> mShadowScript;                                   // shadow mode: the ids of the JavaScript road
  nsTHashSet<uint32_t> mContextRoads;
  nsTHashMap<nsUint32HashKey, nsCString> mErrorTexts;

 private:
  ~NetTap() = default;
};

StaticRefPtr<NetTap> sTap;

nsresult TapAnswerChallenge(nsIChannel* aChannel, nsIInterfaceRequestor* aPrevious, const nsIID& aIID, void** aResult) {
  nsCOMPtr<nsIJugglerNetTapClient> client;
  if (sTap) {
    client = sTap->mClient;
  }
  if (!client || !aChannel) {
    return aPrevious ? aPrevious->GetInterface(aIID, aResult) : NS_ERROR_NO_INTERFACE;
  }
  // No object: nobody offers a window for this challenge, and the 401 or the 407 stays the answer.
  nsCOMPtr<nsISupports> prompt;
  if (NS_FAILED(client->AuthPrompt(aChannel, aPrevious, getter_AddRefs(prompt))) || !prompt) {
    return NS_ERROR_NO_INTERFACE;
  }
  return prompt->QueryInterface(aIID, aResult);
}

NS_IMPL_ISUPPORTS(TapRequest, nsIStreamListener, nsIRequestObserver, nsIInterfaceRequestor,
                  nsINetworkInterceptController, nsIMultiPartChannelListener)

// A part of a multipart response is the request when its base channel is the one of the request.
NetWhich TapRequest::WhichChannel(nsIRequest* aRequest, bool* aPart) {
  *aPart = false;
  if (nsCOMPtr<nsIMultiPartChannel> multipart = do_QueryInterface(aRequest)) {
    *aPart = true;
    nsCOMPtr<nsIChannel> base;
    if (NS_SUCCEEDED(multipart->GetBaseChannel(getter_AddRefs(base))) && base &&
        mLife.Which(TapKey(base)) == NetWhich::Current) {
      return NetWhich::Current;
    }
    return NetWhich::Foreign;
  }
  return mLife.Which(TapKey(aRequest));
}

// A channel that is none of this request's is dropped, as NetworkObserver.js does; in shadow mode, and once a route has
// the request, every call goes on.
NS_IMETHODIMP
TapRequest::OnStartRequest(nsIRequest* aRequest) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  if (!mHandedOver) {
    bool part = false;
    NetWhich which = WhichChannel(aRequest, &part);
    if (which == NetWhich::Foreign && !(sTap && sTap->mShadow)) {
      return NS_OK;
    }
    if (which == NetWhich::Current) {
      mLife.SayRequest();
    }
  }
  return original ? original->OnStartRequest(aRequest) : NS_OK;
}

NS_IMETHODIMP
TapRequest::OnDataAvailable(nsIRequest* aRequest, nsIInputStream* aInputStream, uint64_t aOffset, uint32_t aCount) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  if (!mHandedOver) {
    bool part = false;
    NetWhich which = WhichChannel(aRequest, &part);
    if (which == NetWhich::Foreign && !(sTap && sTap->mShadow)) {
      return NS_OK;
    }
    if (which == NetWhich::Current) {
      // An internal redirect (a service worker) brings no http-on-examine-response.
      mLife.SayResponse(false);
      // In shadow mode JavaScript holds the bodies.
      if (sTap && !sTap->mShadow) {
        return KeepChunk(aRequest, aInputStream, aOffset, aCount, part);
      }
    }
  }
  return original ? original->OnDataAvailable(aRequest, aInputStream, aOffset, aCount) : NS_OK;
}

NS_IMETHODIMP
TapRequest::OnStopRequest(nsIRequest* aRequest, nsresult aStatus) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  bool part = false;
  NetWhich which = WhichChannel(aRequest, &part);
  if (mHandedOver) {
    nsresult rv = original ? original->OnStopRequest(aRequest, aStatus) : NS_OK;
    if (!part) {
      LetGo();
      mChannel = nullptr;
    }
    return rv;
  }
  if (which == NetWhich::Foreign && !(sTap && sTap->mShadow)) {
    return NS_OK;
  }
  if (!part && which == NetWhich::Current && mChannel) {
    nsAutoCString type;
    if (NS_SUCCEEDED(mChannel->GetContentType(type)) && type.EqualsLiteral("multipart/x-mixed-replace")) {
      mLastPartListener = mOriginal;
    }
  }
  nsresult rv = original ? original->OnStopRequest(aRequest, aStatus) : NS_OK;
  // The stop of a part ends nothing: onAfterLastPart does.
  if (!part) {
    mLife.Stopped(which, aStatus);
  }
  return rv;
}

NS_IMETHODIMP
TapRequest::OnAfterLastPart(nsresult aStatus) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  nsCOMPtr<nsIStreamListener> listener = mLastPartListener ? mLastPartListener : mOriginal;
  mLastPartListener = nullptr;
  nsresult rv = NS_OK;
  if (nsCOMPtr<nsIMultiPartChannelListener> multipart = do_QueryInterface(listener)) {
    rv = multipart->OnAfterLastPart(aStatus);
  }
  if (mHandedOver) {
    LetGo();
  } else {
    mLife.Stopped(NetWhich::Current, aStatus);
  }
  return rv;
}

NS_IMETHODIMP
TapRequest::GetInterface(const nsIID& aIID, void** aResult) {
  if (aIID.Equals(NS_GET_IID(nsINetworkInterceptController)) && !mHandedOver) {
    return QueryInterface(aIID, aResult);
  }
  if (!mHandedOver && !(sTap && sTap->mShadow)) {
    if (aIID.Equals(NS_GET_IID(nsIAuthPrompt2)) || aIID.Equals(NS_GET_IID(nsIAuthPromptProvider))) {
      return TapAnswerChallenge(mChannel, mPreviousCallbacks, aIID, aResult);
    }
    if (aIID.Equals(NS_GET_IID(nsIAuthPrompt))) {
      return NS_ERROR_NO_INTERFACE;
    }
  }
  if (!mPreviousCallbacks) {
    return NS_ERROR_NO_INTERFACE;
  }
  return mPreviousCallbacks->GetInterface(aIID, aResult);
}

// A route put while the request was on its way takes it: JavaScript builds its NetworkRequest on the channel.
bool TapRequest::HandOver(nsIURI* aURI, nsIChannel* aChannel, bool* aResult) {
  nsCOMPtr<nsIJugglerNetTapClient> client = sTap->mClient;
  nsCOMPtr<nsILoadInfo> loadInfo = aChannel->LoadInfo();
  if (!client || !sTap->ScriptRoad(loadInfo, mBrowserId)) {
    return false;
  }
  // Set first: JavaScript asks the callbacks of the channel, which are these, for the controller behind them.
  mHandedOver = true;
  if (NS_FAILED(client->TakeForInterception(aURI, aChannel, aResult))) {
    mHandedOver = false;
    return false;
  }
  if (sTap) {
    sTap->Forget(this);
  }
  return true;
}

NS_IMETHODIMP
TapRequest::ShouldPrepareForIntercept(nsIURI* aURI, nsIChannel* aChannel, bool* aResult) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  *aResult = false;
  nsCOMPtr<nsINetworkInterceptController> previous = do_GetInterface(mPreviousCallbacks);
  if (mHandedOver) {
    return previous ? previous->ShouldPrepareForIntercept(aURI, aChannel, aResult) : NS_OK;
  }
  bool current = mChannel && TapObject(aChannel) == mKey;
  if (current && sTap && !sTap->mShadow && mLife.CanBeHandedOver() && HandOver(aURI, aChannel, aResult)) {
    return NS_OK;
  }
  if (previous) {
    bool wanted = false;
    nsresult rv = previous->ShouldPrepareForIntercept(aURI, aChannel, &wanted);
    if (NS_FAILED(rv)) {
      return rv;
    }
    if (wanted) {
      mLife.ServiceWorkerTakes();
      *aResult = true;
      return NS_OK;
    }
  }
  if (current) {
    mLife.SayRequest();
  }
  return NS_OK;
}

NS_IMETHODIMP
TapRequest::ChannelIntercepted(nsIInterceptedChannel* aChannel) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  nsCOMPtr<nsINetworkInterceptController> previous = do_GetInterface(mPreviousCallbacks);
  if (mHandedOver) {
    return previous ? previous->ChannelIntercepted(aChannel) : NS_OK;
  }
  if (sTap && sTap->mShadow) {
    // The controller behind is the one of JavaScript, which decides: the tap only follows what is said.
    (void)mLife.Intercepted(true);
    return previous ? previous->ChannelIntercepted(aChannel) : NS_OK;
  }
  if (mLife.Intercepted(!!previous)) {
    (void)aChannel->InterceptAfterServiceWorkerResets();
    return previous->ChannelIntercepted(aChannel);
  }
  return aChannel->ResetInterceptionWithURI(nullptr);
}

void TapRequest::Say(NetFields&& aFields) {
  RefPtr<JugglerNetRecord> record = new JugglerNetRecord(
      NetRecordHead{mSessionId, nsCString(mLife.RequestId()), mFrameId, mReplaying}, std::move(aFields));
  if (mSendDirect) {
    record->Send(false);
    return;
  }
  sTap->Emit(mBrowserId, mFrameId, record);
}

// _sendOnRequest of NetworkObserver.js.
void TapRequest::SayRequest() {
  if (!sTap || !mChannel) {
    return;
  }
  NetRequestFields fields;
  nsCOMPtr<nsIURI> uri;
  if (NS_SUCCEEDED(mChannel->GetURI(getter_AddRefs(uri))) && uri) {
    (void)uri->GetSpec(fields.mUrl);
  }
  fields.mRedirectedFrom = mLife.RedirectedFrom();
  if (nsCOMPtr<nsIUploadChannel> upload = do_QueryInterface(mChannel)) {
    nsCOMPtr<nsIInputStream> stream;
    // Said late, the stream is on its way to the network: only one that can be cloned is read, without moving it.
    if (NS_SUCCEEDED(upload->GetUploadStream(getter_AddRefs(stream))) &&
        (!mReplaying || NS_InputStreamIsCloneable(stream))) {
      fields.mPostData = ReadNetPostData(stream);
    }
  }
  RefPtr<TapHeaderCollector> collector = new TapHeaderCollector(fields.mHeaders);
  (void)mChannel->VisitRequestHeaders(collector);
  (void)mChannel->GetRequestMethod(fields.mMethod);
  nsCOMPtr<nsILoadInfo> loadInfo = mChannel->LoadInfo();
  fields.mCause = TapCauseName(sTap->mContentTypeNames,
                               static_cast<uint32_t>(loadInfo->GetExternalContentPolicyType()));
  fields.mInternalCause = TapCauseName(sTap->mContentTypeNames,
                                       static_cast<uint32_t>(loadInfo->InternalContentPolicyType()));
  Say(NetFields(std::move(fields)));
}

// _sendOnResponse of NetworkObserver.js. Each group of reads stops at its first failure, as its try block does.
void TapRequest::SayResponse(bool aFromCache, const Maybe<uint32_t>& aStatus, const char* aStatusText) {
  if (!sTap || !mChannel) {
    return;
  }
  NetResponseFields fields;
  if (nsCOMPtr<nsITimedChannel> timed = do_QueryInterface(mChannel)) {
    (void)timed->GetChannelCreationTime(&fields.mTiming.mStart);
    (void)timed->GetDomainLookupStartTime(&fields.mTiming.mDomainLookupStart);
    (void)timed->GetDomainLookupEndTime(&fields.mTiming.mDomainLookupEnd);
    (void)timed->GetConnectStartTime(&fields.mTiming.mConnectStart);
    (void)timed->GetSecureConnectionStartTime(&fields.mTiming.mSecureConnectionStart);
    (void)timed->GetConnectEndTime(&fields.mTiming.mConnectEnd);
    (void)timed->GetRequestStartTime(&fields.mTiming.mRequestStart);
    (void)timed->GetResponseStartTime(&fields.mTiming.mResponseStart);
  }
  fields.mStatus = aStatus.valueOr(0);
  fields.mStatusText.Assign(aStatusText ? aStatusText : "");
  uint32_t status = 0;
  if (NS_SUCCEEDED(mChannel->GetResponseStatus(&status))) {
    fields.mStatus = status;
    nsAutoCString statusText;
    if (NS_SUCCEEDED(mChannel->GetResponseStatusText(statusText))) {
      fields.mStatusText = statusText;
      nsTArray<NetHeader> inForce;
      nsTArray<NetHeader> received;
      RefPtr<TapHeaderCollector> inForceCollector = new TapHeaderCollector(inForce);
      RefPtr<TapHeaderCollector> receivedCollector = new TapHeaderCollector(received);
      if (NS_SUCCEEDED(mChannel->VisitResponseHeaders(inForceCollector)) &&
          NS_SUCCEEDED(mChannel->VisitOriginalResponseHeaders(receivedCollector))) {
        fields.mInForce = std::move(inForce);
        fields.mReceived = std::move(received);
      }
    }
  }
  if (nsCOMPtr<nsIHttpChannelInternal> internal = do_QueryInterface(mChannel)) {
    nsAutoCString address;
    if (NS_SUCCEEDED(internal->GetRemoteAddress(address))) {
      fields.mRemoteAddress = Some(nsCString(address));
      int32_t port = 0;
      if (NS_SUCCEEDED(internal->GetRemotePort(&port))) {
        fields.mRemotePort = Some(port);
      }
    }
  }
  nsCOMPtr<nsITransportSecurityInfo> security;
  (void)mChannel->GetSecurityInfo(getter_AddRefs(security));
  fields.mSecurity = ReadNetSecurity(security, sTap->mTlsVersionNames);
  fields.mFromCache = aFromCache;
  fields.mFromServiceWorker = mLife.FromServiceWorker();
  Say(NetFields(std::move(fields)));
}

// _sendOnRequestFinished of NetworkObserver.js.
void TapRequest::SayFinished(bool aResponseSaid) {
  if (!sTap || !mChannel) {
    return;
  }
  NetFinishedFields fields;
  if (nsCOMPtr<nsITimedChannel> timed = do_QueryInterface(mChannel); timed && aResponseSaid) {
    (void)timed->GetResponseEndTime(&fields.mResponseEndTime);
  }
  (void)mChannel->GetTransferSize(&fields.mTransferSize);
  (void)mChannel->GetEncodedBodySize(&fields.mEncodedBodySize);
  nsAutoCString version;
  if (NS_SUCCEEDED(mChannel->GetProtocolVersion(version))) {
    fields.mProtocolVersion = Some(nsCString(version));
  }
  Say(NetFields(std::move(fields)));
}

void TapRequest::SayFailed(nsresult aStatus) {
  if (!sTap) {
    return;
  }
  NetFailedFields fields;
  sTap->ErrorText(aStatus, fields.mErrorCode);
  // Without a text there is no event: the schema of the client takes a string, and NetworkObserver.js, which gets none
  // for a status of zero, fails the check and sends nothing.
  if (fields.mErrorCode.IsVoid()) {
    return;
  }
  Say(NetFields(std::move(fields)));
}

// NetworkObserver.js onDataAvailable and _keepBody. The chunk of a body that is kept goes to the tee of its copy, which
// hands it to the listener of the channel and writes what the listener read (juggler/bodytee). The copy can be lost, the
// chunk never.
nsresult TapRequest::KeepChunk(nsIRequest* aRequest, nsIInputStream* aStream, uint64_t aOffset, uint32_t aCount,
                               bool aPart) {
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  mBodyBytes += aCount;
  if (aPart) {
    // A multipart response is counted and not kept.
    mBodyLost = true;
    GiveUpBody();
  } else if (!mBodyGivenUp) {
    if (!mKeepBody || mBodyBytes > mMaxBodyBytes) {
      GiveUpBody();
    } else if (!mBodyCopy && NS_FAILED(OpenBody())) {
      mBodyLost = true;
      GiveUpBody();
    }
  }
  if (RefPtr<JugglerBodyCopy> copy = mBodyCopy) {
    // reached speaks of this chunk only once startChunk was said.
    if (NS_SUCCEEDED(copy->StartChunk())) {
      if (nsCOMPtr<nsIStreamListener> tee = copy->Listener()) {
        nsresult rv = tee->OnDataAvailable(aRequest, aStream, aOffset, aCount);
        bool reached = false;
        // A chunk that reached the listener of the channel goes no more: what it answered is the listener's own.
        if (NS_SUCCEEDED(rv) || (NS_SUCCEEDED(copy->GetReached(&reached)) && reached)) {
          return rv;
        }
      }
    }
    mBodyLost = true;
    GiveUpBody();
  }
  return original ? original->OnDataAvailable(aRequest, aStream, aOffset, aCount) : NS_OK;
}

// The file of the body, in the folder of the page, named after the request.
nsresult TapRequest::OpenBody() {
  TapPage* page = sTap ? sTap->PageOf(mBrowserId) : nullptr;
  if (!page) {
    return NS_ERROR_NOT_AVAILABLE;
  }
  nsCOMPtr<nsIFile> file;
  nsresult rv = NS_NewLocalFile(mBodiesDir, getter_AddRefs(file));
  if (NS_SUCCEEDED(rv)) {
    rv = file->Append(NS_ConvertUTF8toUTF16(mLife.RequestId()));
  }
  if (NS_SUCCEEDED(rv)) {
    rv = file->GetPath(mBodyPath);
  }
  if (NS_FAILED(rv)) {
    return rv;
  }
  page->mWroteBodies = true;
  return nsJugglerBodyTee::OpenCopy(mBodyPath, mOriginal, getter_AddRefs(mBodyCopy));
}

void TapRequest::GiveUpBody() {
  mBodyGivenUp = true;
  if (RefPtr<JugglerBodyCopy> copy = mBodyCopy.forget()) {
    (void)copy->GiveUpCopy();
  }
}

// NetworkObserver.js _endAtStop: the body of a request that ends well, kept or not, waits for the client.
void TapRequest::StoreBody() {
  if (!sTap || sTap->mShadow) {
    return;
  }
  TapSession* session = sTap->SessionOf(mBrowserId);
  if (!session || session->mSessionId != mSessionId) {
    return;
  }
  RefPtr<TapBody> body = new TapBody();
  body->mRequestId = mLife.RequestId();
  body->mSize = mBodyBytes;
  body->mLost = mBodyLost;
  // An empty body that passed the listener is known to be empty.
  body->mNotKept = !mListening || mMissed || (!mKeepBody && mBodyBytes > 0);
  if (mBodyCopy) {
    (void)mBodyCopy->FinishCopy();
    body->mCopy = std::move(mBodyCopy);
    body->mDirectory = mBodiesDir;
    body->mPath = mBodyPath;
    session->mWaitingBytes += mBodyBytes;
  }
  mBodyGivenUp = true;
  nsCOMPtr<nsIEncodedChannel> encoded = do_QueryInterface(mChannel);
  nsCOMPtr<nsIUTF8StringEnumerator> encodings;
  bool decoded = false;
  if (encoded && NS_SUCCEEDED(encoded->GetContentEncodings(getter_AddRefs(encodings))) && encodings &&
      NS_SUCCEEDED(encoded->GetApplyConversion(&decoded)) && !decoded) {
    (void)mChannel->GetResponseHeader("Content-Encoding"_ns, body->mContentEncoding);
  }
  session->mBodies.AppendElement(body);
  if (!session->mBodiesSaid &&
      (session->mWaitingBytes >= kBodiesReadyBytes || session->mBodies.Length() >= kBodiesReadyCount)) {
    session->mBodiesSaid = true;
    // JavaScript runs in this call: the session is not read after it.
    if (nsCOMPtr<nsIJugglerNetTapClient> client = sTap->mClient) {
      (void)client->BodiesReady(mBrowserId);
    }
  }
}

void TapRequest::LetGo() {
  mOriginal = nullptr;
  mPreviousCallbacks = nullptr;
  RefPtr<TapRequest> followed = std::move(mFollowed);
  while (followed) {
    followed->mOriginal = nullptr;
    followed->mPreviousCallbacks = nullptr;
    followed = std::move(followed->mFollowed);
  }
}

// The callbacks stay until the last stop: a channel that is still running asks them.
void TapRequest::Ended() {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  if (sTap) {
    sTap->Forget(this);
  }
  GiveUpBody();
  mChannel = nullptr;
  mHopChannel = nullptr;
  mReplacedChannel = nullptr;
}

void TapRequest::Redirected(nsIChannel* aNew, bool aInternal, bool aUpgrade) {
  switch (mLife.Redirect(TapKey(aNew), aInternal, aUpgrade)) {
    case NetRedirect::Ignored:
      return;
    case NetRedirect::Followed:
      mHopChannel = aNew;
      return;
    case NetRedirect::Expected:
      mHopChannel = aNew;
      if (sTap) {
        sTap->mExpected.InsertOrUpdate(TapChannelId(aNew), RefPtr<TapRequest>(this));
      }
      return;
    case NetRedirect::Replaced:
      break;
  }
  nsCOMPtr<nsIHttpChannel> replacement = do_QueryInterface(aNew);
  if (sTap) {
    sTap->mRequests.Remove(mKey);
  }
  mReplacedChannel = mChannel;
  mChannel = replacement;
  mKey = TapObject(aNew);
  if (sTap) {
    sTap->mRequests.InsertOrUpdate(mKey, RefPtr<TapRequest>(this));
  }
}

NS_IMPL_ISUPPORTS(NetTap, nsIJugglerNetTap, nsIObserver, nsIChannelEventSink)

NS_IMETHODIMP
NetTap::Start(nsIJugglerNetTapClient* aClient, const nsTArray<nsCString>& aContentTypeNames,
              const nsTArray<nsCString>& aTlsVersionNames, const nsAString& aShadowPath) {
  NS_ENSURE_ARG(aClient);
  if (mStarted) {
    return NS_ERROR_ALREADY_INITIALIZED;
  }
  nsCOMPtr<nsIObserverService> observers = mozilla::services::GetObserverService();
  nsCOMPtr<nsICategoryManager> categories = do_GetService(NS_CATEGORYMANAGER_CONTRACTID);
  if (!observers || !categories) {
    return NS_ERROR_NOT_AVAILABLE;
  }
  mClient = aClient;
  mContentTypeNames = aContentTypeNames.Clone();
  mTlsVersionNames = aTlsVersionNames.Clone();
  mShadow = !aShadowPath.IsEmpty();
  nsRemoteDebuggingPipe::SetShadow(aShadowPath);
  for (const char* topic : kTapTopics) {
    nsresult rv = observers->AddObserver(this, topic, false);
    NS_ENSURE_SUCCESS(rv, rv);
  }
  nsLiteralCString contract(kTapContractId);
  nsCString previous;
  nsresult rv = categories->AddCategoryEntry(nsLiteralCString(NS_CHANNEL_EVENT_SINK_CATEGORY), contract, contract,
                                             false, true, previous);
  NS_ENSURE_SUCCESS(rv, rv);
  mStarted = true;
  return NS_OK;
}

NS_IMETHODIMP
NetTap::Stop() {
  if (!mStarted) {
    return NS_OK;
  }
  mStarted = false;
  if (nsCOMPtr<nsIObserverService> observers = mozilla::services::GetObserverService()) {
    for (const char* topic : kTapTopics) {
      (void)observers->RemoveObserver(this, topic);
    }
  }
  if (nsCOMPtr<nsICategoryManager> categories = do_GetService(NS_CATEGORYMANAGER_CONTRACTID)) {
    (void)categories->DeleteCategoryEntry(nsLiteralCString(NS_CHANNEL_EVENT_SINK_CATEGORY),
                                          nsLiteralCString(kTapContractId), false);
  }
  // The listeners stay on their channels and go on forwarding.
  EndRequests(Nothing());
  mRequests.Clear();
  mPages.Clear();
  mExpected.Clear();
  mOwned.Clear();
  mScriptHops.Clear();
  mShadowScript.Clear();
  mContextRoads.Clear();
  mClient = nullptr;
  return NS_OK;
}

NS_IMETHODIMP
NetTap::Observe(nsISupports* aSubject, const char* aTopic, const char16_t* aData) {
  nsCOMPtr<nsIHttpChannel> channel = do_QueryInterface(aSubject);
  if (!channel || !mStarted) {
    return NS_OK;
  }
  if (!strcmp(aTopic, "http-on-modify-request")) {
    Modify(channel);
  } else if (!strcmp(aTopic, "service-worker-synthesized-response")) {
    ServiceWorkerAnswered(channel);
  } else if (!strcmp(aTopic, "http-on-stop-request")) {
    Stopped(channel);
  } else {
    Response(channel, strcmp(aTopic, "http-on-examine-response") != 0);
  }
  return NS_OK;
}

void NetTap::Modify(nsIHttpChannel* aChannel) {
  uint64_t id = TapChannelId(aChannel);
  // The hop of a request of the tap: a redirect of it, or its retry with the answer to a challenge.
  if (Maybe<RefPtr<TapRequest>> followed = mExpected.Extract(id)) {
    Open(aChannel, followed->get());
    return;
  }
  if (mScriptHops.EnsureRemoved(id)) {
    if (mShadow) {
      mShadowScript.Insert(id);
    } else {
      (void)mClient->OnRequest(aChannel);
    }
    return;
  }
  // The replacement of an internal redirect: the request has it already.
  if (RefPtr<TapRequest> request = mRequests.Get(TapObject(aChannel))) {
    if (request->mLife.ReplacementStarted() && !mShadow) {
      TapPage* page = mPages.Lookup(request->mBrowserId).DataPtrOrNull();
      if (page) {
        TapSetHeaders(aChannel, page->mExtraHeaders);
      }
    }
    return;
  }
  if (!mShadow && mOwned.Contains(TapObject(aChannel))) {
    (void)mClient->OnRequest(aChannel);
    return;
  }
  // The same for the shadow mode, which knows the channels of the JavaScript road by id: the replacement of one is one of
  // them also when the last route of its page went while it was held.
  if (mShadow && mShadowScript.Contains(id)) {
    return;
  }
  Open(aChannel, nullptr);
}

// The road of a request is chosen here, and the hops of the request inherit it.
void NetTap::Open(nsIHttpChannel* aChannel, TapRequest* aFollowed) {
  nsCOMPtr<nsILoadInfo> loadInfo = aChannel->LoadInfo();
  RefPtr<dom::BrowsingContext> context = TapContext(loadInfo);
  uint64_t browserId = aFollowed ? aFollowed->mBrowserId : (context ? context->BrowserId() : 0);
  if (!aFollowed) {
    bool mainDocument = false;
    if (NS_SUCCEEDED(aChannel->GetIsMainDocumentChannel(&mainDocument)) && mainDocument) {
      if (TapPage* page = PageOf(browserId)) {
        page->mDocumentEnd = TimeStamp();
      }
    }
    if (mainDocument || ScriptRoad(loadInfo, browserId)) {
      if (mShadow) {
        mShadowScript.Insert(TapChannelId(aChannel));
      } else {
        (void)mClient->OnRequest(aChannel);
      }
      return;
    }
  }
  TapPage* page = mPages.Lookup(browserId).DataPtrOrNull();
  TapSession* session = page && page->mSession ? page->mSession.ptr() : nullptr;
  // The main document went to JavaScript: a document here is the one of a frame.
  bool document = false;
  (void)aChannel->GetIsDocument(&document);
  NetWatch watch =
      aFollowed ? NetWatch::Record : NetWatchFor(mShadow, false, !!session, page && page->mEvents, document);
  if (watch == NetWatch::None) {
    return;
  }
  if (page && !mShadow) {
    TapSetHeaders(aChannel, page->mExtraHeaders);
  }
  nsCOMPtr<nsIInterfaceRequestor> callbacks;
  (void)aChannel->GetNotificationCallbacks(getter_AddRefs(callbacks));
  RefPtr<TapCallbacks> mine = do_QueryObject(callbacks);
  if (watch == NetWatch::Callbacks) {
    // A retry of a channel comes back with them. A redirect hands them on to the new channel, which needs its own: a
    // challenge names its channel.
    if (!mine || !mine->IsFor(aChannel)) {
      mine = new TapCallbacks(aChannel, mine ? mine->Previous() : callbacks.get());
      (void)aChannel->SetNotificationCallbacks(mine);
    }
    if (session) {
      Keep(*page, aChannel, TapFrameId(context));
    }
    return;
  }
  nsCOMPtr<nsITraceableChannel> traceable = do_QueryInterface(aChannel);
  if (!traceable) {
    return;
  }
  RefPtr<TapRequest> request = new TapRequest(aChannel, browserId, aFollowed);
  request->mSessionId = aFollowed ? aFollowed->mSessionId : session->mSessionId;
  request->mBodiesDir = aFollowed ? aFollowed->mBodiesDir : session->mBodiesDir;
  request->mMaxBodyBytes = aFollowed ? aFollowed->mMaxBodyBytes : session->mMaxBodyBytes;
  request->mFrameId = TapFrameId(context);
  request->mKeepBody = mShadow || document || (page && page->mBodies) || (aFollowed && aFollowed->mKeepBody);
  if (aFollowed) {
    // Before the request takes the place of the followed one in the table: the followed one finishes, as a hop.
    request->mLife.Follow(aFollowed->mLife);
  }
  nsISupports* key = request->mKey;
  mRequests.InsertOrUpdate(key, request);
  nsCOMPtr<nsIStreamListener> previous;
  if (NS_FAILED(traceable->SetNewListener(request, false, getter_AddRefs(previous)))) {
    mRequests.Remove(key);
    return;
  }
  request->mListening = true;
  // The listener of a hop carries the followed request, which is over: the request takes the one that request inherited.
  // In shadow mode JavaScript has put its own listener of the hop in front, and that one is taken.
  request->mOriginal = aFollowed && !mShadow && aFollowed->mOriginal ? aFollowed->mOriginal : previous;
  request->mPreviousCallbacks = mine ? mine->Previous() : callbacks.get();
  (void)aChannel->SetNotificationCallbacks(request);
  if (aFollowed) {
    request->mLife.SayRequest();
  }
}

void NetTap::Response(nsIHttpChannel* aChannel, bool aFromCache) {
  if (RefPtr<TapRequest> request = mRequests.Get(TapObject(aChannel))) {
    request->mLife.SayResponse(aFromCache);
    return;
  }
  if (!mShadow && mOwned.Contains(TapObject(aChannel))) {
    (void)mClient->OnResponse(aChannel, aFromCache);
    return;
  }
  size_t at = 0;
  if (TapPage* page = QuietOf(TapObject(aChannel), &at)) {
    page->mQuiet[at].mQuiet.Responded(aFromCache);
  }
}

void NetTap::Stopped(nsIHttpChannel* aChannel) {
  nsresult status = NS_OK;
  (void)aChannel->GetStatus(&status);
  // A redirect left the channel: the sink has said where the request goes.
  if (status == NS_BINDING_REDIRECTED) {
    return;
  }
  bool mainDocument = false;
  if (NS_SUCCEEDED(aChannel->GetIsMainDocumentChannel(&mainDocument)) && mainDocument) {
    nsCOMPtr<nsILoadInfo> loadInfo = aChannel->LoadInfo();
    RefPtr<dom::BrowsingContext> context = TapContext(loadInfo);
    if (TapPage* page = context ? PageOf(context->BrowserId()) : nullptr) {
      page->mDocumentEnd = TimeStamp::Now();
    }
  }
  nsISupports* key = TapObject(aChannel);
  if (RefPtr<TapRequest> request = mRequests.Get(key)) {
    if (!request->mListening) {
      request->mLife.Stopped(NetWhich::Current, status);
    }
    return;
  }
  if (RefPtr<TapRequest> followed = mExpected.Get(TapChannelId(aChannel))) {
    if (!followed->mListening) {
      followed->mLife.Stopped(NetWhich::Hop, status);
    }
    return;
  }
  size_t at = 0;
  if (TapPage* page = QuietOf(key, &at)) {
    page->mQuiet[at].mQuiet.Stopped(status);
    page->QuietEnded(at);
  }
}

TapPage* NetTap::QuietOf(const nsISupports* aKey, size_t* aAt) {
  for (auto iter = mPages.Iter(); !iter.Done(); iter.Next()) {
    TapPage& page = iter.Data();
    // The newest first: a channel that comes back is one of the last.
    for (size_t i = page.mQuiet.Length(); i-- > 0;) {
      const TapQuiet& kept = page.mQuiet[i];
      if (!kept.mQuiet.mOver && (kept.mKey == aKey || kept.mHopKey == aKey)) {
        *aAt = i;
        return &page;
      }
    }
  }
  return nullptr;
}

void NetTap::Keep(TapPage& aPage, nsIHttpChannel* aChannel, const nsACString& aFrameId) {
  nsISupports* key = TapObject(aChannel);
  uint64_t id = TapChannelId(aChannel);
  for (size_t i = aPage.mQuiet.Length(); i-- > 0;) {
    TapQuiet& kept = aPage.mQuiet[i];
    if (kept.mQuiet.mOver) {
      continue;
    }
    if (kept.mHopKey == key) {
      // The channel a redirect goes on: the request that follows the one remembered.
      NetQuiet next = kept.mQuiet.Hop(id);
      kept.mHop = nullptr;
      kept.mHopKey = nullptr;
      aPage.mQuiet.AppendElement(TapQuiet(aChannel, std::move(next), aFrameId));
      // Last: it can drop an older one, and it moves the others.
      aPage.QuietEnded(i);
      return;
    }
    if (kept.mKey == key) {
      // The replacement of an internal redirect, or the same channel again.
      kept.mQuiet.Replaced();
      return;
    }
  }
  aPage.mQuiet.AppendElement(TapQuiet(aChannel, NetQuiet(id), aFrameId));
}

void NetTap::Drain(uint64_t aBrowserId) {
  TapPage* page = PageOf(aBrowserId);
  if (!page || !page->mSession || page->mQuiet.IsEmpty()) {
    return;
  }
  // Copied out: what is said can run JavaScript, which can change the pages.
  nsCString sessionId = page->mSession->mSessionId;
  nsString bodiesDir = page->mSession->mBodiesDir;
  uint64_t maxBodyBytes = page->mSession->mMaxBodyBytes;
  bool bodies = page->mBodies;
  nsTArray<TapQuiet> kept = std::move(page->mQuiet);
  page->mQuiet.Clear();
  page->mQuietOver = 0;
  for (TapQuiet& entry : kept) {
    NetQuiet& quiet = entry.mQuiet;
    // A channel that stopped with no notification of it.
    bool pending = false;
    if (!quiet.mOver && !entry.mHop && (NS_FAILED(entry.mChannel->IsPending(&pending)) || !pending)) {
      nsresult status = NS_OK;
      (void)entry.mChannel->GetStatus(&status);
      quiet.Stopped(status);
    }
    RefPtr<TapRequest> request = new TapRequest(entry.mChannel, aBrowserId, nullptr);
    request->mSessionId = sessionId;
    request->mFrameId = entry.mFrameId;
    request->mBodiesDir = bodiesDir;
    request->mMaxBodyBytes = maxBodyBytes;
    request->mReplaying = true;
    if (quiet.mOver) {
      request->mSendDirect = true;
      request->mLife.Replay(quiet);
      continue;
    }
    nsCOMPtr<nsIInterceptedChannel> intercepted = do_QueryInterface(entry.mChannel);
    request->mMissed = !!intercepted;
    request->mKeepBody = bodies && !request->mMissed;
    mRequests.InsertOrUpdate(request->mKey, request);
    // nsHttpChannel refuses a listener once its own was called: the request then ends at http-on-stop-request. A
    // channel a service worker answers never refuses, so its body may be already on its way.
    nsCOMPtr<nsITraceableChannel> traceable = do_QueryInterface(entry.mChannel);
    nsCOMPtr<nsIStreamListener> previous;
    if (traceable && NS_SUCCEEDED(traceable->SetNewListener(request, false, getter_AddRefs(previous)))) {
      request->mOriginal = previous;
      request->mListening = true;
    }
    nsCOMPtr<nsIInterfaceRequestor> callbacks;
    (void)entry.mChannel->GetNotificationCallbacks(getter_AddRefs(callbacks));
    RefPtr<TapCallbacks> mine = do_QueryObject(callbacks);
    // Before the callbacks are set: the channel reads its load context from them as they are set.
    request->mPreviousCallbacks = mine ? mine->Previous() : callbacks.get();
    (void)entry.mChannel->SetNotificationCallbacks(request);
    request->mLife.Replay(quiet);
    request->mReplaying = false;
    if (entry.mHop) {
      request->Redirected(entry.mHop, false, false);
    }
  }
}

void NetTap::ServiceWorkerAnswered(nsIHttpChannel* aChannel) {
  uint64_t id = TapChannelId(aChannel);
  for (const auto& request : mRequests.Values()) {
    request->mLife.ServiceWorkerAnswered(id);
  }
  nsAutoCString requestId;
  requestId.AppendInt(id);
  for (auto iter = mPages.Iter(); !iter.Done(); iter.Next()) {
    for (TapQuiet& kept : iter.Data().mQuiet) {
      if (kept.mQuiet.mRequestId == requestId) {
        kept.mQuiet.mFromServiceWorker = true;
      }
    }
  }
  if (!mShadow && mOwned.Contains(TapObject(aChannel))) {
    (void)mClient->OnServiceWorkerResponse(aChannel);
  }
}

NS_IMETHODIMP
NetTap::AsyncOnChannelRedirect(nsIChannel* aOld, nsIChannel* aNew, uint32_t aFlags,
                               nsIAsyncVerifyRedirectCallback* aCallback) {
  if (mStarted) {
    Redirect(aOld, aNew, aFlags);
  }
  (void)aCallback->OnRedirectVerifyCallback(NS_OK);
  return NS_OK;
}

void NetTap::Redirect(nsIChannel* aOld, nsIChannel* aNew, uint32_t aFlags) {
  nsCOMPtr<nsIHttpChannel> old = do_QueryInterface(aOld);
  if (!old) {
    return;
  }
  bool internal = !!(aFlags & nsIChannelEventSink::REDIRECT_INTERNAL);
  if (RefPtr<TapRequest> request = mRequests.Get(TapObject(aOld))) {
    request->Redirected(aNew, internal, !!(aFlags & nsIChannelEventSink::REDIRECT_STS_UPGRADE));
    return;
  }
  size_t at = 0;
  if (TapPage* page = QuietOf(TapObject(aOld), &at)) {
    TapQuiet& kept = page->mQuiet[at];
    nsCOMPtr<nsIHttpChannel> http = do_QueryInterface(aNew);
    bool fromHop = kept.mHopKey == TapObject(aOld);
    if (internal) {
      // To a channel that is not HTTP nothing changes, as for a request that is listened to.
      if (http && fromHop) {
        kept.mHop = aNew;
        kept.mHopKey = TapObject(aNew);
      } else if (http) {
        kept.mChannel = http;
        kept.mKey = TapObject(aNew);
        kept.mQuiet.Replaced();
      }
    } else if (http) {
      kept.mHop = aNew;
      kept.mHopKey = TapObject(aNew);
      kept.mQuiet.mUpgraded = !!(aFlags & nsIChannelEventSink::REDIRECT_STS_UPGRADE);
    } else {
      // No request follows a redirect to a channel that is not HTTP.
      kept.mQuiet.Stopped(NS_OK);
      page->QuietEnded(at);
    }
    return;
  }
  // Read before JavaScript is told: it moves what it owns.
  bool scripted =
      mShadow ? mShadowScript.Contains(TapChannelId(aOld)) : mOwned.Contains(TapObject(aOld));
  if (!scripted) {
    return;
  }
  if (!mShadow) {
    (void)mClient->OnRedirect(aOld, aNew, aFlags);
  }
  nsCOMPtr<nsIHttpChannel> http = do_QueryInterface(aNew);
  if (!http) {
    return;
  }
  if (!internal) {
    mScriptHops.Insert(TapChannelId(aNew));
  } else if (mShadow) {
    mShadowScript.Insert(TapChannelId(aNew));
  }
}

bool NetTap::ScriptRoad(nsILoadInfo* aLoadInfo, uint64_t aBrowserId) {
  if (mContextRoads.Contains(aLoadInfo->GetOriginAttributes().mUserContextId)) {
    return true;
  }
  TapPage* page = mPages.Lookup(aBrowserId).DataPtrOrNull();
  return page && page->mJavaScript;
}

// A record of a frame the client has not heard of yet, or that waits behind a barrier, goes through JavaScript's queue.
void NetTap::Emit(uint64_t aBrowserId, const nsACString& aFrameId, JugglerNetRecord* aRecord) {
  if (mShadow) {
    aRecord->Send(true);
    return;
  }
  if (!aFrameId.IsEmpty() && mClient) {
    TapPage* page = mPages.Lookup(aBrowserId).DataPtrOrNull();
    if (page && page->mSession && !page->mSession->mOpenFrames.Contains(aFrameId)) {
      (void)mClient->OnHeldRecord(aBrowserId, aRecord);
      return;
    }
  }
  aRecord->Send(false);
}

void NetTap::ErrorText(nsresult aStatus, nsACString& aText) {
  uint32_t key = static_cast<uint32_t>(aStatus);
  if (const nsCString* known = mErrorTexts.Lookup(key).DataPtrOrNull()) {
    aText.Assign(*known);
    return;
  }
  nsAutoCString text;
  if (!mClient || NS_FAILED(mClient->ErrorText(aStatus, text))) {
    aText.SetIsVoid(true);
    return;
  }
  mErrorTexts.InsertOrUpdate(key, nsCString(text));
  aText.Assign(text);
}

void NetTap::Forget(TapRequest* aRequest) {
  if (auto entry = mRequests.Lookup(aRequest->mKey); entry && entry.Data() == aRequest) {
    entry.Remove();
  }
  for (auto iter = mExpected.Iter(); !iter.Done(); iter.Next()) {
    if (iter.Data() == aRequest) {
      iter.Remove();
    }
  }
}

void NetTap::EndRequests(const Maybe<uint64_t>& aBrowserId) {
  // Collected first: a request that ends takes itself out of the tables.
  nsTArray<RefPtr<TapRequest>> ending;
  for (const auto& request : mRequests.Values()) {
    if (!aBrowserId || request->mBrowserId == *aBrowserId) {
      ending.AppendElement(request);
    }
  }
  for (const auto& request : mExpected.Values()) {
    if (!aBrowserId || request->mBrowserId == *aBrowserId) {
      ending.AppendElement(request);
    }
  }
  for (const auto& request : ending) {
    request->mLife.EndWithPage();
  }
}

NS_IMETHODIMP
NetTap::AttachSession(uint64_t aBrowserId, const nsACString& aSessionId, const nsAString& aBodiesDir,
                      uint64_t aMaxBodyBytes) {
  TapPage& page = mPages.LookupOrInsert(aBrowserId);
  page.mSession.reset();
  page.mSession.emplace();
  page.mSession->mSessionId = aSessionId;
  page.mSession->mBodiesDir = aBodiesDir;
  page.mSession->mMaxBodyBytes = aMaxBodyBytes;
  page.mQuiet.Clear();
  page.mQuietOver = 0;
  return NS_OK;
}

NS_IMETHODIMP
NetTap::SetPageLevel(uint64_t aBrowserId, bool aEvents, bool aBodies, uint32_t* aQuietMs) {
  TapPage& page = mPages.LookupOrInsert(aBrowserId);
  bool eventsOn = aEvents && !page.mEvents;
  bool bodiesOn = aBodies && !page.mBodies;
  *aQuietMs = eventsOn ? page.LongestQuietMs() : 0;
  page.mEvents = aEvents;
  page.mBodies = aBodies;
  if (bodiesOn) {
    for (const auto& request : mRequests.Values()) {
      if (request->mBrowserId == aBrowserId && !request->mBodyBytes) {
        request->mKeepBody = true;
      }
    }
  }
  // Last: what it says can run JavaScript, and the page is not read after it.
  if (eventsOn) {
    Drain(aBrowserId);
  }
  return NS_OK;
}

NS_IMETHODIMP
NetTap::TakePastRequests(uint64_t aBrowserId) {
  Drain(aBrowserId);
  return NS_OK;
}

NS_IMETHODIMP
NetTap::DetachSession(uint64_t aBrowserId, bool* aWrote) {
  TapPage* page = PageOf(aBrowserId);
  *aWrote = page && page->mWroteBodies;
  // The requests give up their copies; the finished bodies go with the page, their files with its folder.
  EndRequests(Some(aBrowserId));
  mPages.Remove(aBrowserId);
  return NS_OK;
}

NS_IMETHODIMP
NetTap::SetFrameGate(uint64_t aBrowserId, const nsACString& aFrameId, bool aOpen) {
  TapSession* session = SessionOf(aBrowserId);
  if (!session) {
    return NS_OK;
  }
  if (aOpen) {
    session->mOpenFrames.Insert(aFrameId);
  } else {
    (void)session->mOpenFrames.EnsureRemoved(aFrameId);
  }
  return NS_OK;
}

NS_IMETHODIMP
NetTap::SendRecord(nsIJugglerNetRecord* aRecord) {
  NS_ENSURE_ARG(aRecord);
  // builtinclass: there is no other implementation.
  static_cast<JugglerNetRecord*>(aRecord)->Send(false);
  return NS_OK;
}

NS_IMETHODIMP
NetTap::SetPageRoad(uint64_t aBrowserId, bool aJavaScript) {
  mPages.LookupOrInsert(aBrowserId).mJavaScript = aJavaScript;
  return NS_OK;
}

NS_IMETHODIMP
NetTap::SetContextRoad(uint32_t aUserContextId, bool aJavaScript) {
  if (aJavaScript) {
    mContextRoads.Insert(aUserContextId);
  } else {
    (void)mContextRoads.EnsureRemoved(aUserContextId);
  }
  return NS_OK;
}

NS_IMETHODIMP
NetTap::SetExtraHeaders(uint64_t aBrowserId, const nsTArray<nsCString>& aNamesAndValues) {
  mPages.LookupOrInsert(aBrowserId).mExtraHeaders = aNamesAndValues.Clone();
  return NS_OK;
}

NS_IMETHODIMP
NetTap::Own(nsIChannel* aChannel) {
  NS_ENSURE_ARG(aChannel);
  if (!mShadow) {
    mOwned.PutEntry(TapObject(aChannel));
  }
  return NS_OK;
}

NS_IMETHODIMP
NetTap::Disown(nsIChannel* aChannel) {
  NS_ENSURE_ARG(aChannel);
  mOwned.RemoveEntry(TapObject(aChannel));
  return NS_OK;
}

NS_IMETHODIMP
NetTap::ExpectAuthRetry(nsIChannel* aChannel) {
  NS_ENSURE_ARG(aChannel);
  if (RefPtr<TapRequest> request = mRequests.Get(TapObject(aChannel))) {
    mExpected.InsertOrUpdate(TapChannelId(aChannel), request);
  }
  return NS_OK;
}

NS_IMETHODIMP
NetTap::TakeFinishedBodies(uint64_t aBrowserId, nsTArray<RefPtr<nsIJugglerNetBody>>& aBodies) {
  aBodies.Clear();
  if (TapSession* session = SessionOf(aBrowserId)) {
    aBodies.SwapElements(session->mBodies);
    session->mWaitingBytes = 0;
    session->mBodiesSaid = false;
  }
  return NS_OK;
}

}  // namespace

already_AddRefed<nsIJugglerNetTap> GetNetTapSingleton() {
  if (!sTap) {
    sTap = new NetTap();
    ClearOnShutdown(&sTap);
  }
  RefPtr<NetTap> tap = sTap.get();
  return tap.forget();
}

}  // namespace mozilla::juggler
