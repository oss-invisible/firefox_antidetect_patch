/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include "mozilla/Attributes.h"
#include "mozilla/Mutex.h"
#include "mozilla/MozPromise.h"
#include "mozilla/RefPtr.h"
#include "mozilla/ThreadSafety.h"
#include "nsCOMPtr.h"
#include "nsIJugglerBodyTee.h"
#include "nsISerialEventTarget.h"
#include "nsIStreamListener.h"
#include "nsIThreadRetargetableStreamListener.h"
#include "nsProxyRelease.h"
#include "nsString.h"
#include "nsTArray.h"

namespace mozilla {

class JugglerBodySink;

// What a promise of this component says: true when every byte of a body is on disk (or the folder is gone), false when it is not. Never
// rejected. Not exclusive: finish() and giveUp() answer a second call with the same promise.
typedef MozPromise<bool, nsresult, /* IsExclusive = */ false> JugglerBodyPromise;

// The copy of one body (nsIJugglerBodyCopy), handed over by JugglerTracedListener::TakeBody. Main thread only: what the queue touches is
// the sink, which is thread-safe.
// The promises are MozPromises of bool (see nsIJugglerBodyCopy for what the bool says), so that a gtest tests them without JavaScript;
// the DOM promise of the XPCOM methods is made from them.
class JugglerBodyCopy final : public nsIJugglerBodyCopy {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERBODYCOPY

  explicit JugglerBodyCopy(JugglerBodySink* aSink);

  // The same as finish() and giveUp(), as MozPromises resolved on the queue.
  RefPtr<JugglerBodyPromise> FinishCopy();
  RefPtr<JugglerBodyPromise> GiveUpCopy();

 private:
  ~JugglerBodyCopy();

  RefPtr<JugglerBodySink> mSink;
  RefPtr<JugglerBodyPromise> mFinished;
  RefPtr<JugglerBodyPromise> mGone;
};

// The stream listener of a channel in C++ (nsIJugglerTracedListener). The start and the stop of a request go to the observer (main thread);
// the chunks go on from the thread they arrive on, as the mode of their request says. What is shared between threads is under mMutex, which
// is never held while the original listener, the observer or the queue is called.
class JugglerTracedListener final : public nsIJugglerTracedListener,
                                    public nsIThreadRetargetableStreamListener {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIJUGGLERTRACEDLISTENER
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER
  NS_DECL_NSITHREADRETARGETABLESTREAMLISTENER

  // Main thread. aOriginal may be null here and be given by SetOriginal afterwards, once.
  JugglerTracedListener(nsIJugglerTracedObserver* aObserver, nsIStreamListener* aOriginal);

  // Main thread. The original listener, if it was not given at construction. Said once.
  void SetOriginal(nsIStreamListener* aOriginal);

 private:
  ~JugglerTracedListener();

  struct Entry {
    // Identity only: never dereferenced, no reference kept.
    const nsIRequest* mRequest;
    uint32_t mMode;
  };

  // Main thread: the handles that hold aOriginal for any thread (and, when it takes chunks off the main thread, the same object as that
  // interface). The question to the object is asked here, never with the mutex held.
  static void HoldOriginal(nsIStreamListener* aOriginal, nsMainThreadPtrHandle<nsIStreamListener>& aHandle,
                           nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener>& aRetargetable);
  nsMainThreadPtrHandle<nsIStreamListener> Original();
  nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> OriginalRetargetable();
  Entry* FindLocked(const nsIRequest* aRequest) MOZ_REQUIRES(mMutex);
  // Stops the writes of a sink and has its file deleted on the queue (when the queue is there). Any thread; the mutex is not held.
  static void GiveUpSink(JugglerBodySink* aSink);

  // Set at construction (main thread), never changed.
  nsMainThreadPtrHandle<nsIJugglerTracedObserver> mObserver;

  Mutex mMutex;
  // Non strict: the original listener is called on the thread the channel delivers the chunks on. Released on the main thread.
  nsMainThreadPtrHandle<nsIStreamListener> mOriginal MOZ_GUARDED_BY(mMutex);
  // The same object, asked once on the main thread whether it can receive chunks off it. Null when it cannot.
  nsMainThreadPtrHandle<nsIThreadRetargetableStreamListener> mOriginalRetargetable MOZ_GUARDED_BY(mMutex);
  bool mHasOriginal MOZ_GUARDED_BY(mMutex) = false;
  nsTArray<Entry> mRequests MOZ_GUARDED_BY(mMutex);
  // The request whose start the observer is told of (identity only), while it is told.
  bool mInStart MOZ_GUARDED_BY(mMutex) = false;
  const nsIRequest* mStarting MOZ_GUARDED_BY(mMutex) = nullptr;

  // The body.
  bool mWantCopy MOZ_GUARDED_BY(mMutex) = false;
  nsString mPath MOZ_GUARDED_BY(mMutex);
  uint64_t mMaxSize MOZ_GUARDED_BY(mMutex) = 0;
  uint64_t mSize MOZ_GUARDED_BY(mMutex) = 0;
  bool mLost MOZ_GUARDED_BY(mMutex) = false;
  // Over the cap, given up, lost or taken: nothing is copied from here.
  bool mCopyEnded MOZ_GUARDED_BY(mMutex) = false;
  RefPtr<JugglerBodySink> mSink MOZ_GUARDED_BY(mMutex);
};

// The service Juggler asks for the traced listener of a channel and for the cleanup of the folder of the bodies.
class nsJugglerBodyTee final : public nsIJugglerBodyTee {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERBODYTEE

  static already_AddRefed<nsIJugglerBodyTee> GetSingleton();

  // The one serial queue of the browser, made at the first use. Null after the shutdown of XPCOM.
  static already_AddRefed<nsISerialEventTarget> Queue();
  // A listener of this component with no channel: aOriginal is where the chunks go on to. For the tests; trace() is this and SetNewListener.
  static nsresult MakeTracedListener(nsIJugglerTracedObserver* aObserver, nsIStreamListener* aOriginal,
                                     JugglerTracedListener** aListener);
  // The folder and what is in it, removed on the queue after what was queued before. Resolved with whether it is gone.
  static RefPtr<JugglerBodyPromise> RemoveFolderOnQueue(const nsAString& aPath);

 private:
  nsJugglerBodyTee() = default;
  ~nsJugglerBodyTee() = default;
};

}  // namespace mozilla
