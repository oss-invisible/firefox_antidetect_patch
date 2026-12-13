/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "nsJugglerBodyTee.h"

#include "mozilla/Atomics.h"
#include "mozilla/ClearOnShutdown.h"
#include "mozilla/ErrorResult.h"
#include "mozilla/StaticBackgroundTaskQueue.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/dom/Promise.h"
#include "nsComponentManagerUtils.h"
#include "nsIFile.h"
#include "nsIFileStreams.h"
#include "nsIInputStream.h"
#include "nsIInputStreamTee.h"
#include "nsIOutputStream.h"
#include "nsIRequest.h"
#include "nsITraceableChannel.h"
#include "nsNetCID.h"
#include "nsThreadUtils.h"
#include "nsXPCOM.h"
#include "prio.h"
#include "xpcpublic.h"

namespace mozilla {

// What the input stream tee of a copy (NS_NewInputStreamTeeAsync, made for each chunk by the traced listener) writes to. The tee hands it
// every byte the original listener read from the stream, in the order the listener read them, as events dispatched to the queue; so
// Write, CloseOnQueue and GiveUpOnQueue run on the queue (one thread at a time, in the order of dispatch) and the file is only ever touched
// there. Stop is the one call from the main thread, and an atomic. The file is opened by the first write: the folder is made when it is
// not there.
class JugglerBodySink final : public nsIOutputStream {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIOUTPUTSTREAM

  explicit JugglerBodySink(const nsAString& aPath) : mPath(aPath), mStopped(false), mFailed(false) {}

  // Main thread. No byte after this call reaches the file, those already queued included.
  void Stop() { mStopped = true; }

  // Queue only. Closes the file; true when every byte is on it.
  bool CloseOnQueue() {
    if (!mFile && !mClosed && !mStopped && !mFailed && NS_FAILED(EnsureOpen())) {
      // No byte came: the file is there all the same, empty.
      mFailed = true;
    }
    mClosed = true;
    if (mFile) {
      if (NS_FAILED(mFile->Close())) {
        mFailed = true;
      }
      mFile = nullptr;
    }
    return !mFailed && !mStopped;
  }

  // Queue only. Closes the file and deletes it. A file that was never made, or is gone, is no error.
  void GiveUpOnQueue() {
    mStopped = true;
    mClosed = true;
    if (mFile) {
      (void)mFile->Close();
      mFile = nullptr;
    }
    nsCOMPtr<nsIFile> file;
    if (NS_SUCCEEDED(NS_NewLocalFile(mPath, getter_AddRefs(file)))) {
      (void)file->Remove(false);
    }
  }

 private:
  ~JugglerBodySink() = default;

  nsresult EnsureOpen() {
    if (mFile) {
      return NS_OK;
    }
    nsCOMPtr<nsIFile> file;
    nsresult rv = NS_NewLocalFile(mPath, getter_AddRefs(file));
    NS_ENSURE_SUCCESS(rv, rv);
    nsCOMPtr<nsIFile> parent;
    rv = file->GetParent(getter_AddRefs(parent));
    NS_ENSURE_SUCCESS(rv, rv);
    if (parent) {
      rv = parent->Create(nsIFile::DIRECTORY_TYPE, 0700);
      if (NS_FAILED(rv) && rv != NS_ERROR_FILE_ALREADY_EXISTS) {
        return rv;
      }
    }
    nsCOMPtr<nsIFileOutputStream> out = do_CreateInstance(NS_LOCALFILEOUTPUTSTREAM_CONTRACTID, &rv);
    NS_ENSURE_SUCCESS(rv, rv);
    rv = out->Init(file, PR_WRONLY | PR_CREATE_FILE | PR_TRUNCATE, 0600, 0);
    NS_ENSURE_SUCCESS(rv, rv);
    mFile = out;
    return NS_OK;
  }

  const nsString mPath;
  // Queue only.
  nsCOMPtr<nsIOutputStream> mFile;
  bool mClosed = false;
  // Any thread.
  Atomic<bool> mStopped;
  Atomic<bool> mFailed;
};

NS_IMPL_ISUPPORTS(JugglerBodySink, nsIOutputStream)

// The tee says what it read as many bytes as it wrote: a write that is dropped (the copy was given up or failed) takes them all, or the
// tee's loop would offer them again.
NS_IMETHODIMP JugglerBodySink::Write(const char* aBuf, uint32_t aCount, uint32_t* aWritten) {
  *aWritten = aCount;
  if (mStopped || mFailed || mClosed) {
    return NS_OK;
  }
  nsresult rv = EnsureOpen();
  if (NS_FAILED(rv)) {
    mFailed = true;
    return rv;
  }
  uint32_t done = 0;
  while (done < aCount) {
    uint32_t written = 0;
    rv = mFile->Write(aBuf + done, aCount - done, &written);
    if (NS_FAILED(rv) || written == 0) {
      mFailed = true;
      return NS_FAILED(rv) ? rv : NS_ERROR_FAILURE;
    }
    done += written;
  }
  return NS_OK;
}

// The file is closed by CloseOnQueue and GiveUpOnQueue, never by the tee.
NS_IMETHODIMP JugglerBodySink::Close() { return NS_OK; }

NS_IMETHODIMP JugglerBodySink::Flush() { return NS_OK; }

NS_IMETHODIMP JugglerBodySink::StreamStatus() { return mFailed ? NS_ERROR_FAILURE : NS_OK; }

NS_IMETHODIMP JugglerBodySink::WriteFrom(nsIInputStream*, uint32_t, uint32_t*) { return NS_ERROR_NOT_IMPLEMENTED; }

NS_IMETHODIMP JugglerBodySink::WriteSegments(nsReadSegmentFun, void*, uint32_t, uint32_t*) { return NS_ERROR_NOT_IMPLEMENTED; }

// The tee needs a blocking sink: its events block on the queue's own thread.
NS_IMETHODIMP JugglerBodySink::IsNonBlocking(bool* aNonBlocking) {
  *aNonBlocking = false;
  return NS_OK;
}

namespace {

StaticRefPtr<nsJugglerBodyTee> sService;

// The DOM promise of the caller, settled on the main thread when the promise of the body settles: with its value, and with false for a
// rejection (the promises of this component are never rejected; this is only a guard).
nsresult SettleWith(JSContext* aCx, const RefPtr<JugglerBodyPromise>& aBody, dom::Promise** aPromise) {
  ErrorResult erv;
  RefPtr<dom::Promise> promise = dom::Promise::Create(xpc::CurrentNativeGlobal(aCx), erv);
  if (erv.Failed()) {
    return erv.StealNSResult();
  }
  aBody->Then(
      GetMainThreadSerialEventTarget(), __func__, [promise](bool aValue) { promise->MaybeResolve(aValue); },
      [promise](nsresult) { promise->MaybeResolve(false); });
  promise.forget(aPromise);
  return NS_OK;
}

}  // namespace

NS_IMPL_ISUPPORTS(JugglerBodyCopy, nsIJugglerBodyCopy)

JugglerBodyCopy::JugglerBodyCopy(JugglerBodySink* aSink) : mSink(aSink) {}

// A copy nobody finished or gave up (its owner went without saying) is given up here: the file is closed and deleted on the queue all the same.
JugglerBodyCopy::~JugglerBodyCopy() {
  if (!mFinished && !mGone) {
    (void)GiveUpCopy();
  }
}

// The close is queued after the writes already queued, which hold what they need (the sink, the bytes).
RefPtr<JugglerBodyPromise> JugglerBodyCopy::FinishCopy() {
  MOZ_ASSERT(NS_IsMainThread());
  if (mFinished) {
    return mFinished;
  }
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  if (!queue) {
    mFinished = JugglerBodyPromise::CreateAndResolve(false, __func__);
    return mFinished;
  }
  RefPtr<JugglerBodySink> sink = mSink;
  mFinished = InvokeAsync(queue, __func__, [sink]() { return JugglerBodyPromise::CreateAndResolve(sink->CloseOnQueue(), __func__); });
  return mFinished;
}

RefPtr<JugglerBodyPromise> JugglerBodyCopy::GiveUpCopy() {
  MOZ_ASSERT(NS_IsMainThread());
  if (mGone) {
    return mGone;
  }
  // From here no write adds a byte, whichever of them was queued already.
  mSink->Stop();
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  if (!queue) {
    mGone = JugglerBodyPromise::CreateAndResolve(false, __func__);
    return mGone;
  }
  RefPtr<JugglerBodySink> sink = mSink;
  mGone = InvokeAsync(queue, __func__, [sink]() {
    sink->GiveUpOnQueue();
    return JugglerBodyPromise::CreateAndResolve(true, __func__);
  });
  return mGone;
}

NS_IMETHODIMP JugglerBodyCopy::Finish(JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  return SettleWith(aCx, FinishCopy(), aPromise);
}

NS_IMETHODIMP JugglerBodyCopy::GiveUp(JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  return SettleWith(aCx, GiveUpCopy(), aPromise);
}

// ---- JugglerTracedListener ----

namespace {

#ifdef XP_WIN
constexpr char16_t kPathSeparator = u'\\';
#else
constexpr char16_t kPathSeparator = u'/';
#endif

bool IsPathSeparator(char16_t aChar) {
#ifdef XP_WIN
  return aChar == u'\\' || aChar == u'/';
#else
  return aChar == u'/';
#endif
}

}  // namespace

NS_IMPL_ISUPPORTS(JugglerTracedListener, nsIJugglerTracedListener, nsIThreadRetargetableStreamListener, nsIStreamListener,
                  nsIRequestObserver)

void JugglerTracedListener::HoldOriginal(nsIStreamListener* aOriginal, nsMainThreadPtrHandle<nsIStreamListener>& aHandle,
                                         nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener>& aRetargetable) {
  MOZ_ASSERT(NS_IsMainThread());
  if (!aOriginal) {
    return;
  }
  // Not strict: the chunks reach the original listener on the thread the channel delivers them on. The last reference is released on the
  // main thread whichever thread lets go of it.
  aHandle = new nsMainThreadPtrHolder<nsIStreamListener>("JugglerTracedListener::mOriginal", aOriginal, false);
  nsCOMPtr<nsIThreadRetargetableStreamListener> retargetable = do_QueryInterface(aOriginal);
  if (retargetable) {
    aRetargetable = new nsMainThreadPtrHolder<nsIThreadRetargetableStreamListener>("JugglerTracedListener::mOriginalRetargetable",
                                                                                   retargetable.get(), false);
  }
}

JugglerTracedListener::JugglerTracedListener(nsIJugglerTracedObserver* aObserver, nsIStreamListener* aOriginal)
    : mObserver(new nsMainThreadPtrHolder<nsIJugglerTracedObserver>("JugglerTracedListener::mObserver", aObserver)),
      mMutex("JugglerTracedListener::mMutex") {
  MOZ_ASSERT(NS_IsMainThread());
  if (aOriginal) {
    nsMainThreadPtrHandle<nsIStreamListener> handle;
    nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> retargetable;
    HoldOriginal(aOriginal, handle, retargetable);
    mOriginal = handle;
    mOriginalRetargetable = retargetable;
    mHasOriginal = true;
  }
}

// A copy nobody took is given up here, on the queue, whichever thread lets go of the last reference. The references to the observer and to the
// original listener are released on the main thread by their handles.
JugglerTracedListener::~JugglerTracedListener() { GiveUpSink(mSink); }

void JugglerTracedListener::SetOriginal(nsIStreamListener* aOriginal) {
  MOZ_ASSERT(NS_IsMainThread());
  nsMainThreadPtrHandle<nsIStreamListener> handle;
  nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> retargetable;
  HoldOriginal(aOriginal, handle, retargetable);
  MutexAutoLock lock(mMutex);
  if (mHasOriginal) {
    return;
  }
  mHasOriginal = true;
  mOriginal = handle;
  mOriginalRetargetable = retargetable;
}

nsMainThreadPtrHandle<nsIStreamListener> JugglerTracedListener::Original() {
  MutexAutoLock lock(mMutex);
  return mOriginal;
}

nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> JugglerTracedListener::OriginalRetargetable() {
  MutexAutoLock lock(mMutex);
  return mOriginalRetargetable;
}

JugglerTracedListener::Entry* JugglerTracedListener::FindLocked(const nsIRequest* aRequest) {
  for (Entry& entry : mRequests) {
    if (entry.mRequest == aRequest) {
      return &entry;
    }
  }
  return nullptr;
}

// The writes of the sink are stopped before the delete is queued, so that none of those queued before it makes the file again.
void JugglerTracedListener::GiveUpSink(JugglerBodySink* aSink) {
  if (!aSink) {
    return;
  }
  aSink->Stop();
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  if (!queue) {
    return;
  }
  RefPtr<JugglerBodySink> sink(aSink);
  (void)queue->Dispatch(NS_NewRunnableFunction("JugglerTracedListener::GiveUpSink", [sink] { sink->GiveUpOnQueue(); }),
                        NS_DISPATCH_NORMAL);
}

NS_IMETHODIMP JugglerTracedListener::OnStartRequest(nsIRequest* aRequest) {
  MOZ_ASSERT(NS_IsMainThread());
  RefPtr<JugglerTracedListener> kungFuDeathGrip(this);
  bool wasInStart;
  const nsIRequest* wasStarting;
  {
    MutexAutoLock lock(mMutex);
    if (Entry* entry = FindLocked(aRequest)) {
      entry->mMode = nsIJugglerTracedListener::FORWARD;
    } else {
      mRequests.AppendElement(Entry{aRequest, nsIJugglerTracedListener::FORWARD});
    }
    wasInStart = mInStart;
    wasStarting = mStarting;
    mInStart = true;
    mStarting = aRequest;
  }
  nsresult rv = mObserver->OnTracedStart(this, aRequest);
  {
    MutexAutoLock lock(mMutex);
    mInStart = wasInStart;
    mStarting = wasStarting;
  }
  return rv;
}

NS_IMETHODIMP JugglerTracedListener::OnStopRequest(nsIRequest* aRequest, nsresult aStatus) {
  MOZ_ASSERT(NS_IsMainThread());
  RefPtr<JugglerTracedListener> kungFuDeathGrip(this);
  nsresult rv = mObserver->OnTracedStop(this, aRequest, aStatus);
  {
    MutexAutoLock lock(mMutex);
    if (Entry* entry = FindLocked(aRequest)) {
      mRequests.RemoveElementAt(static_cast<size_t>(entry - mRequests.Elements()));
    }
  }
  return rv;
}

NS_IMETHODIMP JugglerTracedListener::OnDataAvailable(nsIRequest* aRequest, nsIInputStream* aInputStream, uint64_t aOffset,
                                                     uint32_t aCount) {
  uint32_t mode = nsIJugglerTracedListener::FORWARD;
  nsMainThreadPtrHandle<nsIStreamListener> original;
  RefPtr<JugglerBodySink> sink;
  RefPtr<JugglerBodySink> overCap;
  {
    MutexAutoLock lock(mMutex);
    original = mOriginal;
    if (const Entry* entry = FindLocked(aRequest)) {
      mode = entry->mMode;
    }
    if (mode == nsIJugglerTracedListener::KEEP) {
      mSize += aCount;
      if (mWantCopy && !mCopyEnded) {
        if (mSize > mMaxSize) {
          // Over the cap: the copy is given up (not lost), and only the length goes on counting.
          mCopyEnded = true;
          overCap = std::move(mSink);
        } else {
          if (!mSink) {
            mSink = new JugglerBodySink(mPath);
          }
          sink = mSink;
        }
      }
    }
  }

  if (mode == nsIJugglerTracedListener::DROP) {
    return NS_OK;
  }
  if (mode != nsIJugglerTracedListener::KEEP) {
    // The answer of the original listener goes back to the channel as it is.
    return original ? original->OnDataAvailable(aRequest, aInputStream, aOffset, aCount) : NS_ERROR_NOT_INITIALIZED;
  }

  GiveUpSink(overCap);
  // A tee for this chunk, made and let go of inside this call: what the original listener reads from it goes to the file, on the queue.
  nsCOMPtr<nsIInputStream> tee;
  if (sink) {
    nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
    nsresult rv = NS_ERROR_NOT_AVAILABLE;
    if (queue) {
      rv = NS_NewInputStreamTeeAsync(getter_AddRefs(tee), aInputStream, sink.get(), queue.get());
    }
    if (NS_FAILED(rv) || !tee) {
      // The copy is lost for good; the original listener gets the stream as the channel gave it.
      tee = nullptr;
      RefPtr<JugglerBodySink> lost;
      {
        MutexAutoLock lock(mMutex);
        if (!mCopyEnded) {
          mLost = true;
          mCopyEnded = true;
          lost = std::move(mSink);
        }
      }
      GiveUpSink(lost);
    }
  }
  if (original) {
    // The failure of the original listener is not the channel's here.
    (void)original->OnDataAvailable(aRequest, tee ? tee.get() : aInputStream, aOffset, aCount);
  }
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::CheckListenerChain() {
  nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> retargetable = OriginalRetargetable();
  if (!retargetable) {
    return NS_ERROR_NO_INTERFACE;
  }
  return retargetable->CheckListenerChain();
}

NS_IMETHODIMP JugglerTracedListener::OnDataFinished(nsresult aStatus) {
  nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> retargetable = OriginalRetargetable();
  if (!retargetable) {
    return NS_OK;
  }
  return retargetable->OnDataFinished(aStatus);
}

NS_IMETHODIMP JugglerTracedListener::GetOriginalListener(nsIStreamListener** aListener) {
  nsMainThreadPtrHandle<nsIStreamListener> original = Original();
  nsCOMPtr<nsIStreamListener> listener = original ? original.get() : nullptr;
  listener.forget(aListener);
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::Route(uint32_t aMode) {
  MutexAutoLock lock(mMutex);
  if (!mInStart) {
    return NS_ERROR_UNEXPECTED;
  }
  if (aMode != nsIJugglerTracedListener::FORWARD && aMode != nsIJugglerTracedListener::KEEP &&
      aMode != nsIJugglerTracedListener::DROP) {
    return NS_ERROR_INVALID_ARG;
  }
  Entry* entry = FindLocked(mStarting);
  NS_ENSURE_TRUE(entry, NS_ERROR_UNEXPECTED);
  entry->mMode = aMode;
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::KeepBody(const nsAString& aDirectory, const nsAString& aName, uint64_t aMaxSize) {
  MutexAutoLock lock(mMutex);
  if (mWantCopy || mCopyEnded) {
    return NS_ERROR_UNEXPECTED;
  }
  nsString path(aDirectory);
  if (!path.IsEmpty() && !IsPathSeparator(path.Last())) {
    path.Append(kPathSeparator);
  }
  path.Append(aName);
  mPath = path;
  mMaxSize = aMaxSize;
  mWantCopy = true;
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::GetBodySize(uint64_t* aSize) {
  MutexAutoLock lock(mMutex);
  *aSize = mSize;
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::GetBodyLost(bool* aLost) {
  MutexAutoLock lock(mMutex);
  *aLost = mLost;
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::TakeBody(nsIJugglerBodyCopy** aBody) {
  MOZ_ASSERT(NS_IsMainThread());
  *aBody = nullptr;
  RefPtr<JugglerBodySink> sink;
  {
    MutexAutoLock lock(mMutex);
    // Nothing is copied after this, whether or not there is a copy to hand over.
    mCopyEnded = true;
    sink = std::move(mSink);
  }
  if (!sink) {
    return NS_OK;
  }
  RefPtr<JugglerBodyCopy> copy = new JugglerBodyCopy(sink);
  copy.forget(aBody);
  return NS_OK;
}

NS_IMETHODIMP JugglerTracedListener::GiveUpBody() {
  RefPtr<JugglerBodySink> sink;
  {
    MutexAutoLock lock(mMutex);
    mCopyEnded = true;
    sink = std::move(mSink);
  }
  GiveUpSink(sink);
  return NS_OK;
}

NS_IMPL_ISUPPORTS(nsJugglerBodyTee, nsIJugglerBodyTee)

already_AddRefed<nsIJugglerBodyTee> nsJugglerBodyTee::GetSingleton() {
  if (!sService) {
    sService = new nsJugglerBodyTee();
    ClearOnShutdown(&sService);
  }
  return do_AddRef(sService);
}

// One serial queue for the whole browser, made when the first body is opened. A write is then after the cleanup that came before it, and
// after the writes before it, by the order of the queue and never by a time. The streams transport service is not this: its threads run
// events in parallel.
already_AddRefed<nsISerialEventTarget> nsJugglerBodyTee::Queue() {
  static StaticBackgroundTaskQueue sQueue("JugglerBodies");
  return sQueue.Get();
}

nsresult nsJugglerBodyTee::MakeTracedListener(nsIJugglerTracedObserver* aObserver, nsIStreamListener* aOriginal,
                                              JugglerTracedListener** aListener) {
  MOZ_ASSERT(NS_IsMainThread());
  NS_ENSURE_ARG_POINTER(aObserver);
  NS_ENSURE_ARG_POINTER(aOriginal);
  NS_ENSURE_ARG_POINTER(aListener);
  RefPtr<JugglerTracedListener> listener = new JugglerTracedListener(aObserver, aOriginal);
  listener.forget(aListener);
  return NS_OK;
}

RefPtr<JugglerBodyPromise> nsJugglerBodyTee::RemoveFolderOnQueue(const nsAString& aPath) {
  nsCOMPtr<nsISerialEventTarget> queue = Queue();
  if (!queue) {
    return JugglerBodyPromise::CreateAndResolve(false, __func__);
  }
  nsString path(aPath);
  return InvokeAsync(queue, __func__, [path]() {
    bool gone = false;
    nsCOMPtr<nsIFile> folder;
    if (NS_SUCCEEDED(NS_NewLocalFile(path, getter_AddRefs(folder)))) {
      nsresult rv = folder->Remove(true);
      gone = NS_SUCCEEDED(rv) || rv == NS_ERROR_FILE_NOT_FOUND;
    }
    return JugglerBodyPromise::CreateAndResolve(gone, __func__);
  });
}

NS_IMETHODIMP nsJugglerBodyTee::Trace(nsITraceableChannel* aChannel, nsIJugglerTracedObserver* aObserver, nsIStreamListener* aOriginal,
                                      nsIJugglerTracedListener** aListener) {
  MOZ_ASSERT(NS_IsMainThread());
  NS_ENSURE_ARG_POINTER(aChannel);
  NS_ENSURE_ARG_POINTER(aObserver);
  NS_ENSURE_ARG_POINTER(aListener);
  RefPtr<JugglerTracedListener> listener = new JugglerTracedListener(aObserver, aOriginal);
  nsCOMPtr<nsIStreamListener> previous;
  nsresult rv = aChannel->SetNewListener(static_cast<nsIStreamListener*>(listener.get()), false, getter_AddRefs(previous));
  NS_ENSURE_SUCCESS(rv, rv);
  if (!aOriginal) {
    listener->SetOriginal(previous);
  }
  listener.forget(aListener);
  return NS_OK;
}

NS_IMETHODIMP nsJugglerBodyTee::RemoveFolder(const nsAString& aPath, JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  return SettleWith(aCx, RemoveFolderOnQueue(aPath), aPromise);
}

}  // namespace mozilla
