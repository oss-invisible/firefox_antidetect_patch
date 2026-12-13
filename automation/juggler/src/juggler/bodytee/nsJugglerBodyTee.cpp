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
#include "nsIOutputStream.h"
#include "nsIStreamListenerTee.h"
#include "nsNetCID.h"
#include "nsThreadUtils.h"
#include "nsXPCOM.h"
#include "prio.h"
#include "xpcpublic.h"

namespace mozilla {

// What the nsStreamListenerTee of a copy writes to. The tee hands it every byte the original listener read, in the order the listener read
// them, as events dispatched to the queue; so Write, CloseOnQueue and GiveUpOnQueue run on the queue (one thread at a time, in the order
// of dispatch) and the file is only ever touched there. Stop is the one call from the main thread, and an atomic. The file is opened by the
// first write: the folder is made when it is not there.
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

// What the nsStreamListenerTee of a copy hands the chunks to, in place of the original listener: it notes that the chunk reached it, and
// calls the original listener with what the tee gave, answering what the listener answered, as it is. So the caller can tell a tee that
// failed before the listener (a chunk that did not reach it: the page has to get it some other way) from a listener that failed. Main
// thread only, as the tee is. Nothing else is done to the chunk: the stream is the tee's, which is the channel's.
class JugglerListenerForwarder final : public nsIStreamListener {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER

  explicit JugglerListenerForwarder(nsIStreamListener* aOriginal) : mOriginal(aOriginal) {}

  void StartChunk() { mReached = false; }
  bool Reached() const { return mReached; }

 private:
  ~JugglerListenerForwarder() = default;

  nsCOMPtr<nsIStreamListener> mOriginal;
  bool mReached = false;
};

NS_IMPL_ISUPPORTS(JugglerListenerForwarder, nsIStreamListener, nsIRequestObserver)

// The tee is never asked for the start and the stop of the request (the original listener gets them from the channel as it always did),
// but its interface asks for them: they go to the original listener all the same.
NS_IMETHODIMP JugglerListenerForwarder::OnStartRequest(nsIRequest* aRequest) { return mOriginal->OnStartRequest(aRequest); }

NS_IMETHODIMP JugglerListenerForwarder::OnStopRequest(nsIRequest* aRequest, nsresult aStatus) {
  return mOriginal->OnStopRequest(aRequest, aStatus);
}

// Noted before the call: a listener that throws has been reached all the same.
NS_IMETHODIMP JugglerListenerForwarder::OnDataAvailable(nsIRequest* aRequest, nsIInputStream* aInputStream, uint64_t aOffset,
                                                        uint32_t aCount) {
  MOZ_ASSERT(NS_IsMainThread());
  mReached = true;
  return mOriginal->OnDataAvailable(aRequest, aInputStream, aOffset, aCount);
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

JugglerBodyCopy::JugglerBodyCopy(nsIStreamListener* aTee, JugglerListenerForwarder* aForwarder, JugglerBodySink* aSink)
    : mTee(aTee), mForwarder(aForwarder), mSink(aSink) {}

// A copy nobody finished or gave up (its owner went without saying) is given up here: the file is closed and deleted on the queue all the same.
JugglerBodyCopy::~JugglerBodyCopy() {
  if (!mFinished && !mGone) {
    (void)GiveUpCopy();
  }
}

already_AddRefed<nsIStreamListener> JugglerBodyCopy::Listener() const {
  nsCOMPtr<nsIStreamListener> listener = mTee;
  return listener.forget();
}

// The tee is let go here, and with it the original listener: nothing after the end of the request is called on it, and the file's owner can
// live as long as the entry of the body does. The writes already queued hold what they need (the sink, the bytes).
RefPtr<JugglerBodyPromise> JugglerBodyCopy::FinishCopy() {
  MOZ_ASSERT(NS_IsMainThread());
  if (mFinished) {
    return mFinished;
  }
  mTee = nullptr;
  mForwarder = nullptr;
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
  mTee = nullptr;
  mForwarder = nullptr;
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

NS_IMETHODIMP JugglerBodyCopy::GetListener(nsIStreamListener** aListener) {
  *aListener = Listener().take();
  return NS_OK;
}

NS_IMETHODIMP JugglerBodyCopy::StartChunk() {
  MOZ_ASSERT(NS_IsMainThread());
  if (mForwarder) {
    mForwarder->StartChunk();
  }
  return NS_OK;
}

NS_IMETHODIMP JugglerBodyCopy::GetReached(bool* aReached) {
  MOZ_ASSERT(NS_IsMainThread());
  *aReached = mForwarder && mForwarder->Reached();
  return NS_OK;
}

NS_IMETHODIMP JugglerBodyCopy::Finish(JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  return SettleWith(aCx, FinishCopy(), aPromise);
}

NS_IMETHODIMP JugglerBodyCopy::GiveUp(JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  return SettleWith(aCx, GiveUpCopy(), aPromise);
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

nsresult nsJugglerBodyTee::OpenCopy(const nsAString& aPath, nsIStreamListener* aOriginalListener, JugglerBodyCopy** aCopy) {
  MOZ_ASSERT(NS_IsMainThread());
  NS_ENSURE_ARG_POINTER(aOriginalListener);
  NS_ENSURE_ARG_POINTER(aCopy);
  nsCOMPtr<nsISerialEventTarget> queue = Queue();
  NS_ENSURE_TRUE(queue, NS_ERROR_NOT_AVAILABLE);
  nsresult rv;
  nsCOMPtr<nsIStreamListenerTee> tee = do_CreateInstance(NS_STREAMLISTENERTEE_CONTRACTID, &rv);
  NS_ENSURE_SUCCESS(rv, rv);
  RefPtr<JugglerBodySink> sink = new JugglerBodySink(aPath);
  RefPtr<JugglerListenerForwarder> forwarder = new JugglerListenerForwarder(aOriginalListener);
  rv = tee->InitAsync(forwarder, queue, sink, nullptr);
  NS_ENSURE_SUCCESS(rv, rv);
  nsCOMPtr<nsIStreamListener> listener = do_QueryInterface(tee, &rv);
  NS_ENSURE_SUCCESS(rv, rv);
  RefPtr<JugglerBodyCopy> copy = new JugglerBodyCopy(listener, forwarder, sink);
  copy.forget(aCopy);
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

NS_IMETHODIMP nsJugglerBodyTee::Open(const nsAString& aPath, nsIStreamListener* aOriginalListener, nsIJugglerBodyCopy** aCopy) {
  RefPtr<JugglerBodyCopy> copy;
  nsresult rv = OpenCopy(aPath, aOriginalListener, getter_AddRefs(copy));
  NS_ENSURE_SUCCESS(rv, rv);
  copy.forget(aCopy);
  return NS_OK;
}

NS_IMETHODIMP nsJugglerBodyTee::RemoveFolder(const nsAString& aPath, JSContext* aCx, dom::Promise** aPromise) {
  MOZ_ASSERT(NS_IsMainThread());
  return SettleWith(aCx, RemoveFolderOnQueue(aPath), aPromise);
}

}  // namespace mozilla
