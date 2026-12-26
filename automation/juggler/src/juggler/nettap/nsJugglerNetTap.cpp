/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "nsJugglerNetTap.h"

#include "JugglerNetRecord.h"
#include "mozilla/Base64.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/Services.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/dom/BrowsingContext.h"
#include "nsHashKeys.h"
#include "nsIAsyncVerifyRedirectCallback.h"
#include "nsIAuthPrompt.h"
#include "nsICategoryManager.h"
#include "nsIChannel.h"
#include "nsIChannelEventSink.h"
#include "nsIContentPolicy.h"
#include "nsIFile.h"
#include "nsIHttpChannel.h"
#include "nsIHttpChannelInternal.h"
#include "nsIHttpHeaderVisitor.h"
#include "nsIInputStream.h"
#include "nsIInterfaceRequestor.h"
#include "nsIInterfaceRequestorUtils.h"
#include "nsILoadInfo.h"
#include "nsINetworkInterceptController.h"
#include "nsIObserver.h"
#include "nsIObserverService.h"
#include "nsISeekableStream.h"
#include "nsIStreamListener.h"
#include "nsITimedChannel.h"
#include "nsITraceableChannel.h"
#include "nsIURI.h"
#include "nsIUploadChannel2.h"
#include "nsJugglerBodyTee.h"
#include "nsNetCID.h"
#include "nsNetUtil.h"
#include "nsRemoteDebuggingPipe.h"
#include "nsServiceManagerUtils.h"
#include "nsTHashMap.h"
#include "nsThreadUtils.h"
#include "nsXPCOM.h"
#include "nsXPCOMCID.h"

// What NetworkObserver.js does for the requests of a page, without any JavaScript on the main thread. The rules of which channel
// is which, of redirects and of the end of a request are those of that file, method for method.

namespace mozilla::juggler {

namespace {

constexpr char kContractId[] = "@mozilla.org/juggler/nettap;1";

const char* const kTopics[] = {
    "http-on-modify-request",         "http-on-examine-response",        "http-on-examine-cached-response",
    "http-on-examine-merged-response", "service-worker-synthesized-response",
};

// The cap of a request body that is reported and of a response body that is kept (NetworkObserver.js).
constexpr uint64_t kMaxBytes = 10 * 1024 * 1024;
constexpr uint64_t kNoChannelId = UINT64_MAX;

uint64_t ChannelIdOf(nsIRequest* aRequest) {
  nsCOMPtr<nsIIdentChannel> channel = do_QueryInterface(aRequest);
  uint64_t id = 0;
  if (!channel || NS_FAILED(channel->GetChannelId(&id))) {
    return kNoChannelId;
  }
  return id;
}

class HeaderCollector final : public nsIHttpHeaderVisitor {
 public:
  NS_DECL_ISUPPORTS

  explicit HeaderCollector(nsTArray<NetHeader>& aHeaders) : mHeaders(aHeaders) {}

  NS_IMETHOD VisitHeader(const nsACString& aName, const nsACString& aValue) override {
    mHeaders.AppendElement(NetHeader{nsCString(aName), nsCString(aValue)});
    return NS_OK;
  }

 private:
  ~HeaderCollector() = default;

  nsTArray<NetHeader>& mHeaders;
};

NS_IMPL_ISUPPORTS(HeaderCollector, nsIHttpHeaderVisitor)

// The body of the upload in base64: nothing for no upload, for a stream that cannot be read and for one over the cap.
Maybe<nsCString> PostDataOf(nsIHttpChannel* aChannel) {
  nsCOMPtr<nsIUploadChannel2> upload = do_QueryInterface(aChannel);
  int64_t length = 0;
  nsCOMPtr<nsIInputStream> stream;
  if (!upload || NS_FAILED(upload->CloneUploadStream(&length, getter_AddRefs(stream))) || !stream) {
    return Nothing();
  }
  if (nsCOMPtr<nsISeekableStream> seekable = do_QueryInterface(stream)) {
    (void)seekable->Seek(nsISeekableStream::NS_SEEK_SET, 0);
  }
  uint64_t available = 0;
  if (NS_FAILED(stream->Available(&available)) || available > kMaxBytes) {
    return Nothing();
  }
  nsCString data;
  nsCString encoded;
  if (NS_FAILED(NS_ReadInputStreamToString(stream, data, static_cast<int64_t>(available))) ||
      NS_FAILED(Base64Encode(data, encoded))) {
    return Nothing();
  }
  return Some(std::move(encoded));
}

// Which of the channels of a request a notification is about.
enum class Which { Current, Replaced, Hop, Foreign };

// One request: the listener and the notification callbacks of its channel.
class TapRequest final : public nsIStreamListener, public nsIInterfaceRequestor, public nsINetworkInterceptController {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER
  NS_DECL_NSIINTERFACEREQUESTOR
  NS_DECL_NSINETWORKINTERCEPTCONTROLLER

  explicit TapRequest(nsIHttpChannel* aChannel) : mChannel(aChannel) {}

  void OnInternalRedirect(nsIHttpChannel* aNewChannel);
  void SendOnRequest(bool aIntercepted);
  void SendOnResponse(bool aFromCache, uint32_t aStatus = 0, const nsACString& aStatusText = ""_ns);
  void SayFinished(bool aHop);
  void SayFailed(nsresult aStatus);

  nsCOMPtr<nsIHttpChannel> mChannel;
  // The listener of the channel before us, and the callbacks we replaced.
  nsCOMPtr<nsIStreamListener> mOriginal;
  nsCOMPtr<nsIInterfaceRequestor> mPreviousCallbacks;
  // The request this one continues: let go with this one.
  RefPtr<TapRequest> mFollowed;
  nsCOMPtr<nsIRequest> mHop;
  nsCOMPtr<nsIRequest> mReplaced;

  nsCString mSessionId;
  nsString mBodiesDir;
  nsCString mRequestId;
  nsCString mFrameId;
  nsCString mRedirectedFromId;
  uint32_t mRedirectIndex = 0;

  bool mFromServiceWorker = false;
  bool mReplacementPending = false;

 private:
  ~TapRequest() = default;

  Which WhichChannel(nsIRequest* aRequest) const;
  void EndAtStop(Which aWhich, nsresult aStatus);
  void LetGoOfTheChain();
  void Ended();
  nsresult KeepChunk(nsIRequest* aRequest, nsIInputStream* aStream, uint64_t aOffset, uint32_t aCount);
  void GiveUpBody();

  bool mSentOnRequest = false;
  bool mSentOnResponse = false;
  bool mEndSaid = false;
  bool mStartUnsaid = true;
  bool mChannelSaidResponse = false;
  bool mYield = false;

  // The ids of the channels, read when the request ended and let them go.
  bool mEnded = false;
  Maybe<uint64_t> mCurrentId;
  Maybe<uint64_t> mHopId;
  Maybe<uint64_t> mReplacedId;

  RefPtr<JugglerBodyCopy> mBodyCopy;
  bool mBodyGivenUp = false;
  uint64_t mBodyBytes = 0;
};

NS_IMPL_ISUPPORTS(TapRequest, nsIStreamListener, nsIRequestObserver, nsIInterfaceRequestor, nsINetworkInterceptController)

struct TapSession {
  nsCString mSessionId;
  nsString mBodiesDir;
};

class NetTap final : public nsIJugglerNetTap, public nsIObserver, public nsIChannelEventSink {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERNETTAP
  NS_DECL_NSIOBSERVER
  NS_DECL_NSICHANNELEVENTSINK

  NetTap() = default;

  int32_t Level() const { return mLevel; }
  void NameOf(uint32_t aType, nsACString& aName) const;
  void Remove(nsIHttpChannel* aChannel, const TapRequest* aRequest);
  void Set(nsIHttpChannel* aChannel, TapRequest* aRequest) { mRequests.InsertOrUpdate(aChannel, RefPtr{aRequest}); }
  void ForgetExpected(const TapRequest* aRequest);

  // Level 2 and 3: the record goes to the writer thread of the pipe, which makes its text and, at level 3, writes it.
  template <typename Record>
  void Emit(Record&& aRecord);

 private:
  ~NetTap() = default;

  void Open(nsIHttpChannel* aChannel, TapRequest* aFrom);

  int32_t mLevel = 0;
  bool mStarted = false;
  nsTArray<nsCString> mNames;
  nsTHashMap<nsPtrHashKey<nsIHttpChannel>, RefPtr<TapRequest>> mRequests;
  // The channel id a redirect is expected to arrive on, and the request it continues.
  nsTHashMap<nsUint64HashKey, RefPtr<TapRequest>> mExpected;
  nsTHashMap<nsUint64HashKey, TapSession> mSessions;
};

StaticRefPtr<NetTap> sTap;

template <typename Record>
void NetTap::Emit(Record&& aRecord) {
  if (mLevel < 2) {
    return;
  }
  nsCOMPtr<nsISerialEventTarget> writer = nsRemoteDebuggingPipe::Writer();
  if (!writer) {
    return;
  }
  (void)writer->Dispatch(NS_NewRunnableFunction("nsJugglerNetTap::Emit",
                                                [record = std::move(aRecord), level = mLevel] {
                                                  nsCString json;
                                                  record.Write(json);
                                                  if (level >= 3) {
                                                    nsRemoteDebuggingPipe::WriteMessage(json);
                                                  }
                                                }),
                         NS_DISPATCH_NORMAL);
}

Which TapRequest::WhichChannel(nsIRequest* aRequest) const {
  if (mEnded) {
    if (!aRequest) {
      return Which::Foreign;
    }
    const Maybe<uint64_t> id = Some(ChannelIdOf(aRequest));
    if (id == mCurrentId) {
      return Which::Current;
    }
    if (id == mHopId) {
      return Which::Hop;
    }
    return id == mReplacedId ? Which::Replaced : Which::Foreign;
  }
  if (mChannel && SameCOMIdentity(aRequest, mChannel)) {
    return Which::Current;
  }
  if (mHop && SameCOMIdentity(aRequest, mHop)) {
    return Which::Hop;
  }
  if (mReplaced && SameCOMIdentity(aRequest, mReplaced)) {
    return Which::Replaced;
  }
  return Which::Foreign;
}

NS_IMETHODIMP TapRequest::OnStartRequest(nsIRequest* aRequest) {
  const Which which = WhichChannel(aRequest);
  if (which == Which::Foreign) {
    return NS_OK;
  }
  if (which == Which::Current) {
    SendOnRequest(false);
  }
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  return original ? original->OnStartRequest(aRequest) : NS_OK;
}

NS_IMETHODIMP TapRequest::OnDataAvailable(nsIRequest* aRequest, nsIInputStream* aStream, uint64_t aOffset, uint32_t aCount) {
  const Which which = WhichChannel(aRequest);
  if (which == Which::Foreign) {
    return NS_OK;
  }
  if (which == Which::Current) {
    // After an internal redirect (a service worker) the response is told by the listener only.
    SendOnResponse(false);
    mBodyBytes += aCount;
    if (!mBodiesDir.IsEmpty()) {
      return KeepChunk(aRequest, aStream, aOffset, aCount);
    }
  }
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  return original ? original->OnDataAvailable(aRequest, aStream, aOffset, aCount) : NS_OK;
}

NS_IMETHODIMP TapRequest::OnStopRequest(nsIRequest* aRequest, nsresult aStatus) {
  RefPtr<TapRequest> kungFuDeathGrip(this);
  const Which which = WhichChannel(aRequest);
  if (which == Which::Foreign) {
    return NS_OK;
  }
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  const nsresult rv = original ? original->OnStopRequest(aRequest, aStatus) : NS_OK;
  EndAtStop(which, aStatus);
  return rv;
}

void TapRequest::EndAtStop(Which aWhich, nsresult aStatus) {
  if (aWhich != Which::Current) {
    if (aWhich == Which::Hop) {
      // The channel a redirect arrives on was stopped before anyone adopted it: nothing else ends this request.
      if (aStatus == NS_OK) {
        SayFinished(false);
      } else {
        SayFailed(aStatus);
      }
      LetGoOfTheChain();
    } else if (aStatus != NS_OK && mReplacementPending) {
      // The replaced channel is cancelled before the replacement ever started.
      SayFailed(aStatus);
    }
    return;
  }
  if (!mEndSaid) {
    if (aStatus == NS_OK) {
      SendOnResponse(false);
      if (mBodyCopy) {
        // The copy is closed on its queue; nothing here waits for it.
        (void)mBodyCopy->FinishCopy();
        mBodyCopy = nullptr;
      }
      mBodyGivenUp = true;
      SayFinished(false);
    } else {
      SayFailed(aStatus);
    }
  }
  LetGoOfTheChain();
}

void TapRequest::LetGoOfTheChain() {
  RefPtr<TapRequest> request = this;
  while (request) {
    RefPtr<TapRequest> followed = request->mFollowed.forget();
    request->mOriginal = nullptr;
    request->mPreviousCallbacks = nullptr;
    request = std::move(followed);
  }
}

void TapRequest::SayFinished(bool aHop) {
  if (mEndSaid) {
    return;
  }
  mEndSaid = true;
  RefPtr<NetTap> tap = sTap.get();
  // A hop with no response at all says nothing: the request that follows is the one the client hears of.
  if (tap && tap->Level() > 0 && !mStartUnsaid && (mChannelSaidResponse || !aHop)) {
    NetFinishedRecord record;
    record.mSessionId = mSessionId;
    record.mRequestId = mRequestId;
    nsCOMPtr<nsITimedChannel> timed = do_QueryInterface(mChannel);
    if (mChannelSaidResponse && timed) {
      (void)timed->GetResponseEndTime(&record.mResponseEndTime);
    }
    (void)mChannel->GetTransferSize(&record.mTransferSize);
    (void)mChannel->GetEncodedBodySize(&record.mEncodedBodySize);
    nsCString protocol;
    if (NS_SUCCEEDED(mChannel->GetProtocolVersion(protocol))) {
      record.mProtocolVersion = Some(std::move(protocol));
    }
    tap->Emit(std::move(record));
  }
  Ended();
}

void TapRequest::SayFailed(nsresult aStatus) {
  if (mEndSaid) {
    return;
  }
  mEndSaid = true;
  RefPtr<NetTap> tap = sTap.get();
  if (tap && tap->Level() > 0 && !mStartUnsaid) {
    NetFailedRecord record;
    record.mSessionId = mSessionId;
    record.mRequestId = mRequestId;
    record.mStatus = aStatus;
    tap->Emit(std::move(record));
  }
  Ended();
}

// The request holds no channel any more: its channels are told apart by their ids from now on.
void TapRequest::Ended() {
  if (RefPtr<NetTap> tap = sTap.get()) {
    if (mChannel) {
      tap->Remove(mChannel, this);
    }
    tap->ForgetExpected(this);
  }
  GiveUpBody();
  mCurrentId = mChannel ? Some(ChannelIdOf(mChannel)) : Nothing();
  mHopId = mHop ? Some(ChannelIdOf(mHop)) : Nothing();
  mReplacedId = mReplaced ? Some(ChannelIdOf(mReplaced)) : Nothing();
  mChannel = nullptr;
  mHop = nullptr;
  mReplaced = nullptr;
  mEnded = true;
}

void TapRequest::OnInternalRedirect(nsIHttpChannel* aNewChannel) {
  RefPtr<NetTap> tap = sTap.get();
  if (!tap || !mChannel) {
    return;
  }
  tap->Remove(mChannel, this);
  mReplaced = mChannel;
  mChannel = aNewChannel;
  tap->Set(mChannel, this);
  mReplacementPending = true;
  mChannelSaidResponse = false;
}

void TapRequest::SendOnRequest(bool aIntercepted) {
  if (mSentOnRequest) {
    return;
  }
  mSentOnRequest = true;
  if (mEndSaid || mEnded) {
    return;
  }
  mStartUnsaid = false;
  RefPtr<NetTap> tap = sTap.get();
  if (!tap || tap->Level() == 0) {
    return;
  }
  NetRequestRecord record;
  record.mSessionId = mSessionId;
  nsCOMPtr<nsIURI> uri;
  if (NS_SUCCEEDED(mChannel->GetURI(getter_AddRefs(uri))) && uri) {
    (void)uri->GetSpec(record.mUrl);
  }
  record.mFrameId = mFrameId;
  record.mIntercepted = aIntercepted;
  record.mRequestId = mRequestId;
  record.mRedirectedFrom = mRedirectedFromId;
  record.mPostData = PostDataOf(mChannel);
  RefPtr<HeaderCollector> headers = new HeaderCollector(record.mHeaders);
  (void)mChannel->VisitRequestHeaders(headers);
  (void)mChannel->GetRequestMethod(record.mMethod);
  nsCOMPtr<nsILoadInfo> loadInfo = mChannel->LoadInfo();
  tap->NameOf(static_cast<uint32_t>(loadInfo->GetExternalContentPolicyType()), record.mCause);
  tap->NameOf(static_cast<uint32_t>(loadInfo->InternalContentPolicyType()), record.mInternalCause);
  tap->Emit(std::move(record));
}

void TapRequest::SendOnResponse(bool aFromCache, uint32_t aStatus, const nsACString& aStatusText) {
  // A response is never told before its request.
  SendOnRequest(false);
  if (mSentOnResponse) {
    return;
  }
  mSentOnResponse = true;
  if (mEnded) {
    return;
  }
  mChannelSaidResponse = true;
  RefPtr<NetTap> tap = sTap.get();
  if (!tap || tap->Level() == 0) {
    return;
  }
  NetResponseRecord record;
  record.mSessionId = mSessionId;
  record.mRequestId = mRequestId;
  record.mFromCache = aFromCache;
  record.mFromServiceWorker = mFromServiceWorker;
  if (nsCOMPtr<nsITimedChannel> timed = do_QueryInterface(mChannel)) {
    NetTiming& timing = record.mTiming;
    (void)timed->GetChannelCreationTime(&timing.mStart);
    (void)timed->GetDomainLookupStartTime(&timing.mDomainLookupStart);
    (void)timed->GetDomainLookupEndTime(&timing.mDomainLookupEnd);
    (void)timed->GetConnectStartTime(&timing.mConnectStart);
    (void)timed->GetSecureConnectionStartTime(&timing.mSecureConnectionStart);
    (void)timed->GetConnectEndTime(&timing.mConnectEnd);
    (void)timed->GetRequestStartTime(&timing.mRequestStart);
    (void)timed->GetResponseStartTime(&timing.mResponseStart);
  }
  record.mStatus = aStatus;
  record.mStatusText = aStatusText;
  uint32_t status = 0;
  if (NS_SUCCEEDED(mChannel->GetResponseStatus(&status))) {
    record.mStatus = status;
    nsCString text;
    if (NS_SUCCEEDED(mChannel->GetResponseStatusText(text))) {
      record.mStatusText = text;
      RefPtr<HeaderCollector> inForce = new HeaderCollector(record.mInForce);
      (void)mChannel->VisitResponseHeaders(inForce);
      RefPtr<HeaderCollector> received = new HeaderCollector(record.mReceived);
      (void)mChannel->VisitOriginalResponseHeaders(received);
    }
  }
  // Not defined for a response from the cache.
  if (nsCOMPtr<nsIHttpChannelInternal> internal = do_QueryInterface(mChannel)) {
    nsCString address;
    if (NS_SUCCEEDED(internal->GetRemoteAddress(address))) {
      record.mRemoteAddress = Some(std::move(address));
      int32_t port = 0;
      if (NS_SUCCEEDED(internal->GetRemotePort(&port))) {
        record.mRemotePort = Some(port);
      }
    }
  }
  (void)mChannel->GetSecurityInfo(getter_AddRefs(record.mSecurity));
  tap->Emit(std::move(record));
}

NS_IMETHODIMP TapRequest::GetInterface(const nsIID& aIID, void** aResult) {
  if (aIID.Equals(NS_GET_IID(nsINetworkInterceptController))) {
    return QueryInterface(aIID, aResult);
  }
  if (aIID.Equals(NS_GET_IID(nsIAuthPrompt)) || !mPreviousCallbacks) {
    return NS_ERROR_NO_INTERFACE;
  }
  return mPreviousCallbacks->GetInterface(aIID, aResult);
}

// The interception of a service worker goes on as without us; a request nobody else takes is let through at once.
NS_IMETHODIMP TapRequest::ShouldPrepareForIntercept(nsIURI* aURI, nsIChannel* aChannel, bool* aResult) {
  nsCOMPtr<nsINetworkInterceptController> controller = do_GetInterface(mPreviousCallbacks);
  bool theirs = false;
  if (controller && NS_SUCCEEDED(controller->ShouldPrepareForIntercept(aURI, aChannel, &theirs)) && theirs) {
    mYield = true;
    *aResult = true;
    return NS_OK;
  }
  *aResult = false;
  if (mChannel && SameCOMIdentity(aChannel, mChannel)) {
    SendOnRequest(false);
  }
  return NS_OK;
}

NS_IMETHODIMP TapRequest::ChannelIntercepted(nsIInterceptedChannel* aIntercepted) {
  nsCOMPtr<nsINetworkInterceptController> previous;
  if (mYield) {
    previous = do_GetInterface(mPreviousCallbacks);
    mYield = false;
  }
  if (previous) {
    (void)aIntercepted->InterceptAfterServiceWorkerResets();
    return previous->ChannelIntercepted(aIntercepted);
  }
  SendOnRequest(false);
  return aIntercepted->ResetInterceptionWithURI(nullptr);
}

nsresult TapRequest::KeepChunk(nsIRequest* aRequest, nsIInputStream* aStream, uint64_t aOffset, uint32_t aCount) {
  if (!mBodyGivenUp) {
    if (mEnded || mBodyBytes > kMaxBytes) {
      GiveUpBody();
    } else if (!mBodyCopy) {
      nsCOMPtr<nsIFile> file;
      nsAutoString path;
      if (NS_FAILED(NS_NewLocalFile(mBodiesDir, getter_AddRefs(file))) ||
          NS_FAILED(file->Append(NS_ConvertUTF8toUTF16(mRequestId))) || NS_FAILED(file->GetPath(path)) ||
          NS_FAILED(nsJugglerBodyTee::OpenCopy(path, mOriginal, getter_AddRefs(mBodyCopy)))) {
        GiveUpBody();
      }
    }
  }
  nsCOMPtr<nsIStreamListener> original = mOriginal;
  if (RefPtr<JugglerBodyCopy> copy = mBodyCopy) {
    bool asked = false;
    nsresult rv = copy->StartChunk();
    if (NS_SUCCEEDED(rv)) {
      asked = true;
      nsCOMPtr<nsIStreamListener> tee = copy->Listener();
      rv = tee ? tee->OnDataAvailable(aRequest, aStream, aOffset, aCount) : NS_ERROR_FAILURE;
      if (NS_SUCCEEDED(rv)) {
        return rv;
      }
    }
    // A chunk that reached the listener of the channel is not handed to it again.
    bool reached = false;
    if (asked && NS_SUCCEEDED(copy->GetReached(&reached)) && reached) {
      return rv;
    }
    GiveUpBody();
  }
  return original ? original->OnDataAvailable(aRequest, aStream, aOffset, aCount) : NS_OK;
}

void TapRequest::GiveUpBody() {
  mBodyGivenUp = true;
  if (RefPtr<JugglerBodyCopy> copy = mBodyCopy.forget()) {
    (void)copy->GiveUpCopy();
  }
}

NS_IMPL_ISUPPORTS(NetTap, nsIJugglerNetTap, nsIObserver, nsIChannelEventSink)

void NetTap::NameOf(uint32_t aType, nsACString& aName) const {
  const uint32_t type = aType ? aType : static_cast<uint32_t>(nsIContentPolicy::TYPE_OTHER);
  if (type < mNames.Length()) {
    aName = mNames[type];
  } else {
    aName.AssignLiteral("TYPE_OTHER");
  }
}

void NetTap::Remove(nsIHttpChannel* aChannel, const TapRequest* aRequest) {
  if (mRequests.Get(aChannel) == aRequest) {
    mRequests.Remove(aChannel);
  }
}

void NetTap::ForgetExpected(const TapRequest* aRequest) {
  for (auto iter = mExpected.Iter(); !iter.Done(); iter.Next()) {
    if (iter.Data() == aRequest) {
      iter.Remove();
    }
  }
}

NS_IMETHODIMP NetTap::Start(int32_t aLevel, const nsTArray<nsCString>& aContentTypeNames) {
  mLevel = aLevel;
  mNames = aContentTypeNames.Clone();
  if (mStarted) {
    return NS_OK;
  }
  nsCOMPtr<nsIObserverService> observers = services::GetObserverService();
  nsCOMPtr<nsICategoryManager> categories = do_GetService(NS_CATEGORYMANAGER_CONTRACTID);
  if (!observers || !categories) {
    return NS_ERROR_NOT_AVAILABLE;
  }
  for (const char* topic : kTopics) {
    const nsresult rv = observers->AddObserver(this, topic, false);
    if (NS_FAILED(rv)) {
      return rv;
    }
  }
  nsCString previous;
  const nsresult rv = categories->AddCategoryEntry(nsLiteralCString(NS_CHANNEL_EVENT_SINK_CATEGORY),
                                                   nsLiteralCString(kContractId), nsLiteralCString(kContractId),
                                                   false, true, previous);
  if (NS_FAILED(rv)) {
    return rv;
  }
  mStarted = true;
  return NS_OK;
}

NS_IMETHODIMP NetTap::Stop() {
  if (!mStarted) {
    return NS_OK;
  }
  mStarted = false;
  if (nsCOMPtr<nsIObserverService> observers = services::GetObserverService()) {
    for (const char* topic : kTopics) {
      (void)observers->RemoveObserver(this, topic);
    }
  }
  if (nsCOMPtr<nsICategoryManager> categories = do_GetService(NS_CATEGORYMANAGER_CONTRACTID)) {
    (void)categories->DeleteCategoryEntry(nsLiteralCString(NS_CHANNEL_EVENT_SINK_CATEGORY), nsLiteralCString(kContractId), false);
  }
  mRequests.Clear();
  mExpected.Clear();
  mSessions.Clear();
  return NS_OK;
}

NS_IMETHODIMP NetTap::AttachSession(uint64_t aBrowserId, const nsACString& aSessionId, const nsAString& aBodiesDir) {
  mSessions.InsertOrUpdate(aBrowserId, TapSession{nsCString(aSessionId), nsString(aBodiesDir)});
  return NS_OK;
}

NS_IMETHODIMP NetTap::DetachSession(uint64_t aBrowserId) {
  mSessions.Remove(aBrowserId);
  return NS_OK;
}

NS_IMETHODIMP NetTap::Observe(nsISupports* aSubject, const char* aTopic, const char16_t* aData) {
  nsCOMPtr<nsIHttpChannel> channel = do_QueryInterface(aSubject);
  if (!channel) {
    return NS_OK;
  }
  const nsDependentCString topic(aTopic);
  if (topic.EqualsLiteral("http-on-modify-request")) {
    Maybe<RefPtr<TapRequest>> from = mExpected.Extract(ChannelIdOf(channel));
    if (from) {
      Open(channel, *from);
    } else if (RefPtr<TapRequest> request = mRequests.Get(channel)) {
      // The replacement of an internal redirect started.
      request->mReplacementPending = false;
    } else {
      Open(channel, nullptr);
    }
    return NS_OK;
  }
  if (topic.EqualsLiteral("service-worker-synthesized-response")) {
    nsAutoCString id;
    id.AppendInt(ChannelIdOf(channel));
    for (const auto& request : mRequests.Values()) {
      if (request->mRequestId == id) {
        request->mFromServiceWorker = true;
      }
    }
    return NS_OK;
  }
  if (RefPtr<TapRequest> request = mRequests.Get(channel)) {
    request->SendOnResponse(!topic.EqualsLiteral("http-on-examine-response"));
  }
  return NS_OK;
}

void NetTap::Open(nsIHttpChannel* aChannel, TapRequest* aFrom) {
  nsCOMPtr<nsILoadInfo> loadInfo = aChannel->LoadInfo();
  if (!aFrom) {
    // Documents and frames stay with NetworkObserver.js.
    const ExtContentPolicyType type = loadInfo->GetExternalContentPolicyType();
    if (type == ExtContentPolicy::TYPE_DOCUMENT || type == ExtContentPolicy::TYPE_SUBDOCUMENT) {
      return;
    }
  }
  RefPtr<dom::BrowsingContext> bc = loadInfo->GetFrameBrowsingContext();
  if (!bc) {
    bc = loadInfo->GetAssociatedBrowsingContext();
  }
  if (!bc) {
    bc = loadInfo->GetBrowsingContext();
  }
  TapSession session;
  if (!aFrom && (!bc || !mSessions.Get(bc->BrowserId(), &session))) {
    return;
  }

  const uint64_t channelId = ChannelIdOf(aChannel);
  RefPtr<TapRequest> request = new TapRequest(aChannel);
  request->mSessionId = aFrom ? aFrom->mSessionId : session.mSessionId;
  request->mBodiesDir = aFrom ? aFrom->mBodiesDir : session.mBodiesDir;
  if (bc) {
    if (bc->GetParent()) {
      request->mFrameId.AssignLiteral("subframe-");
      request->mFrameId.AppendInt(bc->Id());
    } else {
      request->mFrameId.AssignLiteral("mainframe-");
      request->mFrameId.AppendInt(bc->BrowserId());
    }
  }
  request->mRequestId.AppendInt(channelId);
  if (aFrom) {
    request->mRedirectedFromId = aFrom->mRequestId;
    request->mRedirectIndex = aFrom->mRedirectIndex + 1;
    request->mRequestId.AppendLiteral("-redirect");
    request->mRequestId.AppendInt(request->mRedirectIndex);
    // The request the redirect continues ends here, before the map takes the channel (a proxy that asks for credentials
    // answers on the same channel).
    aFrom->SayFinished(true);
    aFrom->mHop = nullptr;
  }
  mRequests.InsertOrUpdate(aChannel, RefPtr{request});

  nsCOMPtr<nsITraceableChannel> traceable = do_QueryInterface(aChannel);
  nsCOMPtr<nsIStreamListener> previous;
  if (!traceable || NS_FAILED(traceable->SetNewListener(request, false, getter_AddRefs(previous)))) {
    mRequests.Remove(aChannel);
    return;
  }
  // The listener of a redirect is inherited, without the request before.
  request->mOriginal = aFrom ? aFrom->mOriginal : previous;
  request->mFollowed = aFrom;
  (void)aChannel->GetNotificationCallbacks(getter_AddRefs(request->mPreviousCallbacks));
  (void)aChannel->SetNotificationCallbacks(request);
  if (aFrom) {
    request->SendOnRequest(false);
  }
}

NS_IMETHODIMP NetTap::AsyncOnChannelRedirect(nsIChannel* aOldChannel, nsIChannel* aNewChannel, uint32_t aFlags,
                                             nsIAsyncVerifyRedirectCallback* aCallback) {
  nsCOMPtr<nsIHttpChannel> oldChannel = do_QueryInterface(aOldChannel);
  nsCOMPtr<nsIHttpChannel> newChannel = do_QueryInterface(aNewChannel);
  RefPtr<TapRequest> request = oldChannel ? mRequests.Get(oldChannel) : nullptr;
  if (request) {
    if (!newChannel) {
      // No request will ever follow: what the channel says reaches this request.
      if (!(aFlags & nsIChannelEventSink::REDIRECT_INTERNAL)) {
        request->mHop = aNewChannel;
      }
    } else if (aFlags & nsIChannelEventSink::REDIRECT_INTERNAL) {
      request->OnInternalRedirect(newChannel);
    } else {
      if (aFlags & nsIChannelEventSink::REDIRECT_STS_UPGRADE) {
        // An HSTS upgrade is told as a 307.
        request->SendOnResponse(false, 307, "Temporary Redirect"_ns);
      }
      request->mHop = newChannel;
      mExpected.InsertOrUpdate(ChannelIdOf(newChannel), RefPtr{request});
    }
  }
  (void)aCallback->OnRedirectVerifyCallback(NS_OK);
  return NS_OK;
}

}  // namespace

already_AddRefed<nsIJugglerNetTap> GetNetTapSingleton() {
  if (!sTap) {
    sTap = new NetTap();
    ClearOnShutdown(&sTap);
  }
  return do_AddRef(sTap);
}

}  // namespace mozilla::juggler
