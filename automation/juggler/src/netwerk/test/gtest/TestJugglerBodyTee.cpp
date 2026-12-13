/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The copy of a response body that Juggler keeps for Network.getResponseBody (juggler/bodytee): the traced listener of a channel
// (nsIJugglerTracedListener: the stream listener of a channel in C++, whose start and stop go to an observer and whose chunks never do)
// gives each KEEP chunk to the original listener over Mozilla's input stream tee (NS_NewInputStreamTeeAsync), which writes what the
// listener reads to a file on one serial queue; takeBody hands the copy over, to be finished or given up. The tests use the C++ side of
// the component (the MozPromises that the DOM promises of the XPCOM methods are made from), so no JavaScript runs. Every wait is the
// event loop spinning until a promise settles, never a time. The traced listener is driven with fake requests and a C++ observer.
//
// The copy that takeBody hands over:
//
//   ChunksReachTheListenerEqualAndTheFileInOrder     the original gets every chunk as it came; the file has them in order; one queue
//   FinishSettlesOnTheQueueAfterTheFileIsClosed      the promise of finish() is not settled before the queue closed the file
//   GiveUpStopsTheWritesAndTheFileGoesOnTheQueue     after giveUp() no byte is written, the file is deleted, finish() says false
//
// The traced listener:
//
//   TracedKeepChunksReachTheOriginalAndTheFileInOrder   KEEP: the original gets every chunk equal, the copy has them in order
//   TracedForwardHandsTheFailureBackKeepDoesNot         FORWARD returns the original's answer, KEEP returns NS_OK; each chunk delivered once
//   TracedDropReachesNobody                             DROP: NS_OK, the original is not called, nothing is counted
//   TracedSizeCountsKeepChunksOnlyPastTheCapToo         bodySize is the bytes of the KEEP chunks, those over the cap too
//   TracedOverTheCapTheFileGoesAndTheBytesStillArrive   no copy to take, bodyLost false, the original still gets every byte
//   TracedGiveUpBodyStopsTheCopy                        the writes queued before it make no file, nor the chunks after it
//   TracedDestructorGivesUpACopyNobodyTook              the last reference gone: the file is deleted on the queue
//   TracedCheckListenerChainAndOnDataFinishedAreTheOriginals   both cases: an original that retargets, and one that does not
//   TracedChunksOnABackgroundThreadReachTheOriginalAndTheFile  OnDataAvailable off the main thread
//   TracedRouteWorksOnlyInsideAStart                    route outside a start is NS_ERROR_UNEXPECTED, an unknown mode NS_ERROR_INVALID_ARG
//   TracedStartAndStopGoToTheObserverOnly               the observer's answer is returned as it is; the original is not called; the request is forgotten
//   TracedTakeBodyIsGivenOnceAndNothingIsCopiedAfter    the second take is null; a chunk after the first take is not copied
//
// A lost copy (the tee or the queue was not there for a chunk) has no test: the queue is gone only after the shutdown of XPCOM, and
// nsInputStreamTee's constructor-time setters do not fail, so no natural trigger exists without a test-only seam in the product.
//
// Red on the old code, for each test, is written where the test asks for it.

#include <algorithm>

#include "gtest/gtest.h"
#include "mozilla/Assertions.h"
#include "mozilla/Monitor.h"
#include "mozilla/SpinEventLoopUntil.h"
#include "mozilla/gtest/MozAssertions.h"
#include "nsCOMPtr.h"
#include "nsDirectoryServiceDefs.h"
#include "nsDirectoryServiceUtils.h"
#include "nsIFile.h"
#include "nsIInputStream.h"
#include "nsIRequest.h"
#include "nsIStreamListener.h"
#include "nsIThread.h"
#include "nsIThreadRetargetableStreamListener.h"
#include "nsJugglerBodyTee.h"
#include "nsNetUtil.h"
#include "nsStreamUtils.h"
#include "nsString.h"
#include "nsStringStream.h"
#include "nsThreadUtils.h"
#include "prinrval.h"

using namespace mozilla;

namespace {

// The listener of a channel as the copy sees it: it reads every byte of the stream it is given (what it reads is what the tee writes).
class RecordingListener final : public nsIStreamListener {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER

  nsCString mReceived;
  uint32_t mChunks = 0;
  uint32_t mStarts = 0;
  uint32_t mStops = 0;
  // What OnDataAvailable answers, after it read the chunk.
  nsresult mAnswer = NS_OK;
  // A chunk was given to it off the main thread.
  bool mOffMainThread = false;

 private:
  ~RecordingListener() = default;
};

NS_IMPL_ISUPPORTS(RecordingListener, nsIStreamListener, nsIRequestObserver)

NS_IMETHODIMP RecordingListener::OnStartRequest(nsIRequest*) {
  mStarts++;
  return NS_OK;
}

NS_IMETHODIMP RecordingListener::OnStopRequest(nsIRequest*, nsresult) {
  mStops++;
  return NS_OK;
}

NS_IMETHODIMP RecordingListener::OnDataAvailable(nsIRequest*, nsIInputStream* aStream, uint64_t, uint32_t aCount) {
  char buffer[512];
  uint32_t left = aCount;
  while (left) {
    uint32_t read = 0;
    nsresult rv = aStream->Read(buffer, std::min<uint32_t>(sizeof(buffer), left), &read);
    NS_ENSURE_SUCCESS(rv, rv);
    if (!read) {
      break;
    }
    mReceived.Append(buffer, read);
    left -= read;
  }
  mChunks++;
  if (!NS_IsMainThread()) {
    mOffMainThread = true;
  }
  return mAnswer;
}

// An original listener that takes chunks off the main thread (nsIThreadRetargetableStreamListener): what it answers to the two
// questions of the chain is set by the test, and what it was asked is kept.
class JugglerRetargetableListener final : public nsIThreadRetargetableStreamListener {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIREQUESTOBSERVER
  NS_DECL_NSISTREAMLISTENER
  NS_DECL_NSITHREADRETARGETABLESTREAMLISTENER

  nsresult mCheckAnswer = NS_OK;
  nsresult mFinishedAnswer = NS_OK;
  nsresult mFinishedWith = NS_OK;
  uint32_t mChecks = 0;
  uint32_t mFinished = 0;

 private:
  ~JugglerRetargetableListener() = default;
};

NS_IMPL_ISUPPORTS(JugglerRetargetableListener, nsIThreadRetargetableStreamListener, nsIStreamListener, nsIRequestObserver)

NS_IMETHODIMP JugglerRetargetableListener::OnStartRequest(nsIRequest*) { return NS_OK; }

NS_IMETHODIMP JugglerRetargetableListener::OnStopRequest(nsIRequest*, nsresult) { return NS_OK; }

NS_IMETHODIMP JugglerRetargetableListener::OnDataAvailable(nsIRequest*, nsIInputStream* aStream, uint64_t, uint32_t aCount) {
  nsCString bytes;
  return NS_ConsumeStream(aStream, aCount, bytes);
}

NS_IMETHODIMP JugglerRetargetableListener::CheckListenerChain() {
  mChecks++;
  return mCheckAnswer;
}

NS_IMETHODIMP JugglerRetargetableListener::OnDataFinished(nsresult aStatus) {
  mFinished++;
  mFinishedWith = aStatus;
  return mFinishedAnswer;
}

// A request for the traced listener to tell apart: only its identity matters.
class JugglerFakeRequest final : public nsIRequest {
 public:
  NS_DECL_ISUPPORTS

  NS_IMETHOD GetName(nsACString& aName) override {
    aName.AssignLiteral("JugglerFakeRequest");
    return NS_OK;
  }
  NS_IMETHOD IsPending(bool* aResult) override {
    *aResult = false;
    return NS_OK;
  }
  NS_IMETHOD GetStatus(nsresult* aStatus) override {
    *aStatus = NS_OK;
    return NS_OK;
  }
  NS_IMETHOD SetCanceledReason(const nsACString&) override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD GetCanceledReason(nsACString&) override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD CancelWithReason(nsresult, const nsACString&) override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD Cancel(nsresult) override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD Suspend() override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD Resume() override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD GetLoadGroup(nsILoadGroup** aLoadGroup) override {
    *aLoadGroup = nullptr;
    return NS_OK;
  }
  NS_IMETHOD SetLoadGroup(nsILoadGroup*) override { return NS_OK; }
  NS_IMETHOD GetLoadFlags(nsLoadFlags* aLoadFlags) override {
    *aLoadFlags = 0;
    return NS_OK;
  }
  NS_IMETHOD SetLoadFlags(nsLoadFlags) override { return NS_OK; }
  NS_IMETHOD GetTRRMode(nsIRequest::TRRMode*) override { return NS_ERROR_NOT_IMPLEMENTED; }
  NS_IMETHOD SetTRRMode(nsIRequest::TRRMode) override { return NS_ERROR_NOT_IMPLEMENTED; }

 private:
  ~JugglerFakeRequest() = default;
};

NS_IMPL_ISUPPORTS(JugglerFakeRequest, nsIRequest)

// What JavaScript is in production: told of the start and the stop of a request, and says how the chunks of the request that starts go.
// The test sets the mode before it starts a request.
class JugglerTestObserver final : public nsIJugglerTracedObserver {
 public:
  NS_DECL_ISUPPORTS
  NS_DECL_NSIJUGGLERTRACEDOBSERVER

  uint32_t mMode = nsIJugglerTracedListener::FORWARD;
  // Also asks for a mode that does not exist, during the start; and asks for one during the stop.
  bool mAlsoTryAnUnknownMode = false;
  nsresult mStartAnswer = NS_OK;
  nsresult mStopAnswer = NS_OK;

  uint32_t mStarts = 0;
  uint32_t mStops = 0;
  const nsIRequest* mStartedRequest = nullptr;
  const nsIRequest* mStoppedRequest = nullptr;
  nsresult mStopStatus = NS_OK;
  nsresult mRouteInStart = NS_ERROR_NOT_INITIALIZED;
  nsresult mUnknownModeInStart = NS_ERROR_NOT_INITIALIZED;
  nsresult mRouteInStop = NS_ERROR_NOT_INITIALIZED;

 private:
  ~JugglerTestObserver() = default;
};

NS_IMPL_ISUPPORTS(JugglerTestObserver, nsIJugglerTracedObserver)

NS_IMETHODIMP JugglerTestObserver::OnTracedStart(nsIJugglerTracedListener* aListener, nsIRequest* aRequest) {
  mStarts++;
  mStartedRequest = aRequest;
  if (mAlsoTryAnUnknownMode) {
    mUnknownModeInStart = aListener->Route(99);
  }
  mRouteInStart = aListener->Route(mMode);
  return mStartAnswer;
}

NS_IMETHODIMP JugglerTestObserver::OnTracedStop(nsIJugglerTracedListener* aListener, nsIRequest* aRequest, nsresult aStatus) {
  mStops++;
  mStoppedRequest = aRequest;
  mStopStatus = aStatus;
  mRouteInStop = aListener->Route(nsIJugglerTracedListener::KEEP);
  return mStopAnswer;
}

// A task on the queue that does not end until the main thread opens the gate: whatever is queued after it waits behind it.
class Gate final {
 public:
  NS_INLINE_DECL_THREADSAFE_REFCOUNTING(Gate)

  void Wait() {
    // Runs on the background queue of the tee, never on the main thread, which would block its event loop.
    MOZ_RELEASE_ASSERT(!NS_IsMainThread());
    MonitorAutoLock lock(mMonitor);
    while (!mOpen) {
      lock.Wait();
    }
  }

  void Open() {
    MonitorAutoLock lock(mMonitor);
    mOpen = true;
    lock.NotifyAll();
  }

 private:
  ~Gate() = default;

  Monitor mMonitor{"TestJugglerBodyTee gate"};
  bool mOpen = false;
};

// What a promise of the component settled with, after the event loop spun until it did.
struct Settled {
  bool mDone = false;
  bool mValue = false;
};

void SpinUntilSettled(const RefPtr<JugglerBodyPromise>& aPromise, Settled* aSettled) {
  aPromise->Then(
      GetCurrentSerialEventTarget(), __func__,
      [aSettled](bool aValue) {
        aSettled->mValue = aValue;
        aSettled->mDone = true;
      },
      [aSettled](nsresult) { aSettled->mDone = true; });
  EXPECT_TRUE(SpinEventLoopUntil("TestJugglerBodyTee: a promise of the component settles"_ns, [&] { return aSettled->mDone; }));
}

// The same bytes in every test: chunks of every length from 1 to 700, every byte value among them.
nsCString ChunkOf(uint32_t aIndex) {
  const uint32_t size = 1 + (aIndex * 37) % 700;
  nsCString chunk;
  chunk.SetLength(size);
  for (uint32_t j = 0; j < size; j++) {
    chunk.BeginWriting()[j] = static_cast<char>((aIndex * 31 + j * 7) & 0xFF);
  }
  return chunk;
}

class StealthJugglerBodyTee : public ::testing::Test {
 protected:
  void SetUp() override {
    nsCOMPtr<nsIFile> temp;
    ASSERT_NS_SUCCEEDED(NS_GetSpecialDirectory(NS_OS_TEMP_DIR, getter_AddRefs(temp)));
    nsAutoString name(u"JugglerBodyTee-");
    name.Append(NS_ConvertUTF8toUTF16(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    name.Append(u"-");
    name.AppendInt(static_cast<uint32_t>(PR_IntervalNow()));
    ASSERT_NS_SUCCEEDED(temp->Clone(getter_AddRefs(mFolder)));
    ASSERT_NS_SUCCEEDED(mFolder->Append(name));
  }

  void TearDown() override {
    if (mFolder) {
      (void)mFolder->Remove(true);
    }
  }

  // <folder>/page/<name>: neither the folder of the test nor `page` is there when the first chunk is written, as the folder of a page is
  // not there when its first body arrives.
  nsCOMPtr<nsIFile> FileNamed(const char* aName) {
    nsCOMPtr<nsIFile> file;
    EXPECT_NS_SUCCEEDED(mFolder->Clone(getter_AddRefs(file)));
    EXPECT_NS_SUCCEEDED(file->Append(u"page"_ns));
    EXPECT_NS_SUCCEEDED(file->AppendNative(nsDependentCString(aName)));
    return file;
  }

  static nsString PathOf(nsIFile* aFile) {
    nsString path;
    EXPECT_NS_SUCCEEDED(aFile->GetPath(path));
    return path;
  }

  static nsCString ReadFile(nsIFile* aFile) {
    nsCString bytes;
    nsCOMPtr<nsIInputStream> input;
    EXPECT_NS_SUCCEEDED(NS_NewLocalFileInputStream(getter_AddRefs(input), aFile));
    if (input) {
      EXPECT_NS_SUCCEEDED(NS_ConsumeStream(input, UINT32_MAX, bytes));
      (void)input->Close();
    }
    return bytes;
  }

  // ---- the traced listener ----

  static nsString DirectoryOf(nsIFile* aFile) {
    nsCOMPtr<nsIFile> parent;
    EXPECT_NS_SUCCEEDED(aFile->GetParent(getter_AddRefs(parent)));
    return PathOf(parent);
  }

  // The listener of a channel, as Juggler has it: an observer that routes, and an original listener.
  struct Rig {
    RefPtr<JugglerTestObserver> mObserver = new JugglerTestObserver();
    RefPtr<RecordingListener> mOriginal = new RecordingListener();
    RefPtr<JugglerTracedListener> mListener;
  };

  static Rig MakeRig() {
    Rig rig;
    EXPECT_NS_SUCCEEDED(nsJugglerBodyTee::MakeTracedListener(rig.mObserver, rig.mOriginal, getter_AddRefs(rig.mListener)));
    EXPECT_TRUE(rig.mListener);
    return rig;
  }

  // The request starts, and the observer routes it to aMode.
  static void Start(Rig& aRig, nsIRequest* aRequest, uint32_t aMode) {
    aRig.mObserver->mMode = aMode;
    EXPECT_NS_SUCCEEDED(aRig.mListener->OnStartRequest(aRequest));
  }

  // One chunk of a request, to the traced listener; what it answers.
  static nsresult Chunk(JugglerTracedListener* aListener, nsIRequest* aRequest, const nsCString& aChunk, uint64_t* aOffset) {
    nsCOMPtr<nsIInputStream> stream;
    EXPECT_NS_SUCCEEDED(NS_NewCStringInputStream(getter_AddRefs(stream), aChunk));
    nsresult rv = aListener->OnDataAvailable(aRequest, stream, *aOffset, aChunk.Length());
    *aOffset += aChunk.Length();
    return rv;
  }

  // Every write queued before this call has run when it returns.
  static void SettleQueue() {
    nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
    ASSERT_TRUE(queue);
    Settled marker;
    SpinUntilSettled(InvokeAsync(queue, __func__, [] { return JugglerBodyPromise::CreateAndResolve(true, __func__); }), &marker);
  }

  // What takeBody hands over, as the concrete copy; null when it hands nothing.
  static RefPtr<JugglerBodyCopy> Take(JugglerTracedListener* aListener) {
    nsCOMPtr<nsIJugglerBodyCopy> body;
    EXPECT_NS_SUCCEEDED(aListener->TakeBody(getter_AddRefs(body)));
    return RefPtr<JugglerBodyCopy>(static_cast<JugglerBodyCopy*>(body.get()));
  }

  static uint64_t SizeOf(JugglerTracedListener* aListener) {
    uint64_t size = 0;
    EXPECT_NS_SUCCEEDED(aListener->GetBodySize(&size));
    return size;
  }

  static bool LostOf(JugglerTracedListener* aListener) {
    bool lost = true;
    EXPECT_NS_SUCCEEDED(aListener->GetBodyLost(&lost));
    return lost;
  }

  nsCOMPtr<nsIFile> mFolder;
};

}  // namespace

// 2,000 chunks of 1 to 700 bytes go through the traced listener in KEEP: the original listener gets each one equal, and the copy it hands
// over has the same bytes in the same order in the file, written on the queue. The folder of the file (two levels, none of them there) is
// made by the first write.
// Red on the old code: with the queue of the writes not serial (a target that runs events in parallel, as the stream transport service's
// pool does: `StaticBackgroundTaskQueue sQueue("JugglerBodies")` in nsJugglerBodyTee::Queue(), the target of the NS_NewInputStreamTeeAsync
// of JugglerTracedListener::OnDataAvailable), the write events of one copy overlap and the file comes out out of order or short.
TEST_F(StealthJugglerBodyTee, ChunksReachTheListenerEqualAndTheFileInOrder) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);
  nsCOMPtr<nsISerialEventTarget> again = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue == again) << "the queue of the browser is one";

  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("chunks");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"chunks"_ns, UINT64_MAX));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);

  nsCString expected;
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 2000; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
  }
  ASSERT_EQ(rig.mOriginal->mChunks, 2000u);
  ASSERT_TRUE(rig.mOriginal->mReceived.Equals(expected)) << "the original listener must get every chunk as it came";

  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  ASSERT_TRUE(copy);
  Settled finished;
  SpinUntilSettled(copy->FinishCopy(), &finished);
  ASSERT_TRUE(finished.mValue) << "every byte is on disk";
  ASSERT_TRUE(ReadFile(file).Equals(expected)) << "the file must have the bytes of the original listener, in order";

  // The cleanup of the folder goes through the same queue and leaves nothing.
  Settled removed;
  SpinUntilSettled(nsJugglerBodyTee::RemoveFolderOnQueue(PathOf(mFolder)), &removed);
  ASSERT_TRUE(removed.mValue);
  bool exists = true;
  ASSERT_NS_SUCCEEDED(mFolder->Exists(&exists));
  ASSERT_FALSE(exists);
}

// The promise of finish() settles from the queue, after the file is closed. A gate holds the queue: finish() is queued behind it and
// a runnable of the main thread opens it afterwards, so a promise settled before the queue ran (the callback below then runs before that
// runnable) is seen. Once settled the file is closed: it is deleted (a file that is open is not, on Windows) and had every byte.
// Red on the old code: with finish() resolved at once (on the main thread, before the close is queued: the
// `mFinished = InvokeAsync(queue, ..., sink->CloseOnQueue() ...)` of JugglerBodyCopy::FinishCopy), `openedWhenSettled` is false; with the
// file not closed (the `mFile->Close()` of JugglerBodySink::CloseOnQueue), the removal fails on Windows.
TEST_F(StealthJugglerBodyTee, FinishSettlesOnTheQueueAfterTheFileIsClosed) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);
  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("finish");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"finish"_ns, UINT64_MAX));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);

  nsCString expected;
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 200; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
  }
  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  ASSERT_TRUE(copy);

  // The gate comes after the 200 writes and before the close.
  RefPtr<Gate> gate = new Gate();
  ASSERT_NS_SUCCEEDED(queue->Dispatch(NS_NewRunnableFunction("TestJugglerBodyTee gate", [gate] {
    MOZ_RELEASE_ASSERT(!NS_IsMainThread());
    gate->Wait();
  })));
  bool gateOpened = false;
  bool openedWhenSettled = false;
  Settled finished;
  RefPtr<JugglerBodyPromise> promise = copy->FinishCopy();
  promise->Then(
      GetCurrentSerialEventTarget(), __func__,
      [&](bool aValue) {
        openedWhenSettled = gateOpened;
        finished.mValue = aValue;
        finished.mDone = true;
      },
      [&](nsresult) { finished.mDone = true; });
  ASSERT_NS_SUCCEEDED(NS_DispatchToMainThread(NS_NewRunnableFunction("TestJugglerBodyTee open the gate", [&] {
    gateOpened = true;
    gate->Open();
  })));
  ASSERT_TRUE(SpinEventLoopUntil("TestJugglerBodyTee: finish() settles"_ns, [&] { return finished.mDone; }));

  EXPECT_TRUE(openedWhenSettled) << "finish() settled before the queue was free: the file was not closed by the queue";
  EXPECT_TRUE(finished.mValue);
  EXPECT_TRUE(ReadFile(file).Equals(expected)) << "the file has every byte";
  // Said twice, answered twice with the same promise.
  Settled again;
  SpinUntilSettled(copy->FinishCopy(), &again);
  EXPECT_TRUE(again.mValue);
  EXPECT_NS_SUCCEEDED(file->Remove(false)) << "the file is closed: it can be deleted";
}

// giveUp(): no byte is written from then on, the file is deleted on the queue (after what was queued before), and finish() says false.
// The delivery goes on: the original listener gets the chunks that come after the give-up (the delivery is not the copy's), and none of them
// makes the file again. First a copy whose file exists (the writes ran) and is then given up: the file is deleted (closed first, or Windows
// refuses). Then a copy given up while its writes are still queued behind a gate, with more chunks coming after the give-up.
// Red on the old code: with the delete missing (the `file->Remove(false)` of JugglerBodySink::GiveUpOnQueue, or the `mFile->Close()` before
// it, on Windows), `exists` is true in the first case; with the `mStopped = true` of GiveUpOnQueue missing, finish() after the give-up says
// true; with the `mCopyEnded = true` of JugglerTracedListener::TakeBody missing, the chunks after the take make a new sink on the same path
// and the file is there again at the end of the second case. The `mSink->Stop()` of JugglerBodyCopy::GiveUpCopy alone is not seen by this
// test: the queue is serial, so the writes queued before the give-up have run (and their file is deleted) before the delete runs either way.
TEST_F(StealthJugglerBodyTee, GiveUpStopsTheWritesAndTheFileGoesOnTheQueue) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);

  // a copy whose file exists
  {
    Rig rig = MakeRig();
    nsCOMPtr<nsIFile> file = FileNamed("existing");
    ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"existing"_ns, UINT64_MAX));
    RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
    Start(rig, request, nsIJugglerTracedListener::KEEP);
    uint64_t offset = 0;
    for (uint32_t i = 0; i < 50; i++) {
      ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, ChunkOf(i), &offset));
    }
    RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
    ASSERT_TRUE(copy);
    // The writes ran when a task queued after them did.
    SettleQueue();
    bool exists = false;
    ASSERT_NS_SUCCEEDED(file->Exists(&exists));
    ASSERT_TRUE(exists) << "the writes made the file";

    Settled gone;
    SpinUntilSettled(copy->GiveUpCopy(), &gone);
    ASSERT_TRUE(gone.mValue);
    ASSERT_NS_SUCCEEDED(file->Exists(&exists));
    ASSERT_FALSE(exists) << "the file is deleted on the queue, closed first";
    Settled finished;
    SpinUntilSettled(copy->FinishCopy(), &finished);
    ASSERT_TRUE(finished.mDone);
    ASSERT_FALSE(finished.mValue) << "a body that was given up is not written";
  }

  // a copy given up while its writes are queued, and more chunks after it
  {
    Rig rig = MakeRig();
    nsCOMPtr<nsIFile> file = FileNamed("queued");
    ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"queued"_ns, UINT64_MAX));
    RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
    Start(rig, request, nsIJugglerTracedListener::KEEP);

    RefPtr<Gate> gate = new Gate();
    ASSERT_NS_SUCCEEDED(queue->Dispatch(NS_NewRunnableFunction("TestJugglerBodyTee gate", [gate] {
      MOZ_RELEASE_ASSERT(!NS_IsMainThread());
      gate->Wait();
    })));
    nsCString expected;
    uint64_t offset = 0;
    for (uint32_t i = 0; i < 50; i++) {
      nsCString chunk = ChunkOf(i);
      expected.Append(chunk);
      ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
    }
    RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
    ASSERT_TRUE(copy);
    RefPtr<JugglerBodyPromise> giveUp = copy->GiveUpCopy();
    for (uint32_t i = 50; i < 100; i++) {
      nsCString chunk = ChunkOf(i);
      expected.Append(chunk);
      ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
    }
    RefPtr<JugglerBodyPromise> marker = InvokeAsync(queue, __func__, [] { return JugglerBodyPromise::CreateAndResolve(true, __func__); });
    ASSERT_NS_SUCCEEDED(NS_DispatchToMainThread(NS_NewRunnableFunction("TestJugglerBodyTee open the gate", [gate] { gate->Open(); })));
    Settled gone;
    SpinUntilSettled(giveUp, &gone);
    ASSERT_TRUE(gone.mValue);
    Settled last;
    SpinUntilSettled(marker, &last);  // every write queued after the give-up has run

    bool exists = true;
    ASSERT_NS_SUCCEEDED(file->Exists(&exists));
    ASSERT_FALSE(exists) << "no write after the give-up made the file again";
    ASSERT_TRUE(rig.mOriginal->mReceived.Equals(expected)) << "the delivery is not the copy's: the original listener got all 100 chunks";
    Settled finished;
    SpinUntilSettled(copy->FinishCopy(), &finished);
    ASSERT_FALSE(finished.mValue);
  }
}

// ---- the traced listener ----

// KEEP: 2,000 chunks of 1 to 700 bytes go to the original listener, equal and each once, and the copy the traced listener hands over has them
// in order, in the file aDirectory + the separator of the platform + aName (a folder that is not there is made by the first write). The
// start and the stop of the request went to the observer, and not to the original listener.
// Red on the old code: with a listener that hands the chunks to the original with no tee (or a file made at another path), the file is
// missing or empty and `ReadFile` is not `expected`.
TEST_F(StealthJugglerBodyTee, TracedKeepChunksReachTheOriginalAndTheFileInOrder) {
  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("kept");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"kept"_ns, UINT64_MAX));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);

  nsCString expected;
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 2000; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
  }
  ASSERT_EQ(rig.mOriginal->mChunks, 2000u) << "each chunk is given to the original listener once";
  ASSERT_TRUE(rig.mOriginal->mReceived.Equals(expected));
  ASSERT_EQ(SizeOf(rig.mListener), expected.Length());
  ASSERT_FALSE(LostOf(rig.mListener));

  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  ASSERT_TRUE(copy);
  Settled finished;
  SpinUntilSettled(copy->FinishCopy(), &finished);
  ASSERT_TRUE(finished.mValue) << "every byte is on disk";
  ASSERT_TRUE(ReadFile(file).Equals(expected)) << "the file has the bytes of the original listener, in order";

  ASSERT_NS_SUCCEEDED(rig.mListener->OnStopRequest(request, NS_OK));
  ASSERT_EQ(rig.mObserver->mStarts, 1u);
  ASSERT_EQ(rig.mObserver->mStops, 1u);
  ASSERT_EQ(rig.mOriginal->mStarts, 0u) << "the start and the stop of a request go to the observer: the original is told by it";
  ASSERT_EQ(rig.mOriginal->mStops, 0u);
}

// FORWARD hands the failure of the original listener back to the channel (a swallowed one ended in a crash once); KEEP does not, and a
// request that was never started is FORWARD. In every case the original listener gets the chunk once.
// Red on the old code: a FORWARD that returns NS_OK, or a KEEP that returns the failure.
TEST_F(StealthJugglerBodyTee, TracedForwardHandsTheFailureBackKeepDoesNot) {
  Rig rig = MakeRig();
  rig.mOriginal->mAnswer = NS_ERROR_ABORT;
  RefPtr<JugglerFakeRequest> forwarded = new JugglerFakeRequest();
  RefPtr<JugglerFakeRequest> kept = new JugglerFakeRequest();
  RefPtr<JugglerFakeRequest> unknown = new JugglerFakeRequest();
  Start(rig, forwarded, nsIJugglerTracedListener::FORWARD);
  Start(rig, kept, nsIJugglerTracedListener::KEEP);

  uint64_t offset = 0;
  const nsCString chunk = ChunkOf(3);
  EXPECT_EQ(Chunk(rig.mListener, forwarded, chunk, &offset), NS_ERROR_ABORT);
  EXPECT_EQ(rig.mOriginal->mChunks, 1u);
  EXPECT_EQ(Chunk(rig.mListener, kept, chunk, &offset), NS_OK) << "the failure of the original listener is not the channel's here";
  EXPECT_EQ(rig.mOriginal->mChunks, 2u);
  EXPECT_EQ(Chunk(rig.mListener, unknown, chunk, &offset), NS_ERROR_ABORT) << "a request never started here is FORWARD";
  EXPECT_EQ(rig.mOriginal->mChunks, 3u);
  nsCString all;
  all.Append(chunk);
  all.Append(chunk);
  all.Append(chunk);
  EXPECT_TRUE(rig.mOriginal->mReceived.Equals(all));
  EXPECT_EQ(SizeOf(rig.mListener), chunk.Length()) << "only the KEEP chunk is counted";
}

// DROP goes nowhere: NS_OK, the original listener is not called, and nothing is counted or written.
// Red on the old code: a DROP that reaches the original listener.
TEST_F(StealthJugglerBodyTee, TracedDropReachesNobody) {
  Rig rig = MakeRig();
  rig.mOriginal->mAnswer = NS_ERROR_ABORT;
  nsCOMPtr<nsIFile> file = FileNamed("dropped");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"dropped"_ns, UINT64_MAX));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::DROP);
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 20; i++) {
    ASSERT_EQ(Chunk(rig.mListener, request, ChunkOf(i), &offset), NS_OK);
  }
  EXPECT_EQ(rig.mOriginal->mChunks, 0u);
  EXPECT_EQ(SizeOf(rig.mListener), 0u);
  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  EXPECT_FALSE(copy);
  SettleQueue();
  bool exists = true;
  ASSERT_NS_SUCCEEDED(file->Exists(&exists));
  EXPECT_FALSE(exists);
}

// bodySize is the bytes of the KEEP chunks and of no other, those over the cap too; with no copy wanted the chunks are counted all the same.
// Red on the old code: a size that counts the FORWARD chunks, or stops at the cap.
TEST_F(StealthJugglerBodyTee, TracedSizeCountsKeepChunksOnlyPastTheCapToo) {
  Rig rig = MakeRig();
  RefPtr<JugglerFakeRequest> forwarded = new JugglerFakeRequest();
  RefPtr<JugglerFakeRequest> dropped = new JugglerFakeRequest();
  RefPtr<JugglerFakeRequest> kept = new JugglerFakeRequest();
  Start(rig, forwarded, nsIJugglerTracedListener::FORWARD);
  Start(rig, dropped, nsIJugglerTracedListener::DROP);
  Start(rig, kept, nsIJugglerTracedListener::KEEP);
  uint64_t offset = 0;
  uint64_t keepBytes = 0;
  // no copy wanted yet: counted
  for (uint32_t i = 0; i < 10; i++) {
    nsCString chunk = ChunkOf(i);
    keepBytes += chunk.Length();
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, kept, chunk, &offset));
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, forwarded, ChunkOf(i + 100), &offset));
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, dropped, ChunkOf(i + 200), &offset));
    EXPECT_EQ(SizeOf(rig.mListener), keepBytes);
  }
  // a copy wanted with a cap far below: still counted
  nsCOMPtr<nsIFile> file = FileNamed("counted");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"counted"_ns, 100));
  for (uint32_t i = 10; i < 30; i++) {
    nsCString chunk = ChunkOf(i);
    keepBytes += chunk.Length();
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, kept, chunk, &offset));
    EXPECT_EQ(SizeOf(rig.mListener), keepBytes);
  }
}

// Over the cap the copy is given up, not lost: the file is gone, there is nothing to take, bodyLost is false, and the original listener
// still gets every byte. The cap is on the bytes counted, this chunk included.
// Red on the old code: a file that is left, a copy handed over past the cap, or a bodyLost true.
TEST_F(StealthJugglerBodyTee, TracedOverTheCapTheFileGoesAndTheBytesStillArrive) {
  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("capped");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"capped"_ns, 1500));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);

  nsCString expected;
  uint64_t offset = 0;
  bool sawTheFile = false;
  for (uint32_t i = 0; i < 40; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
    if (!sawTheFile && SizeOf(rig.mListener) <= 1500) {
      SettleQueue();
      ASSERT_NS_SUCCEEDED(file->Exists(&sawTheFile));
    }
  }
  ASSERT_GT(expected.Length(), 1500u);
  EXPECT_TRUE(sawTheFile) << "under the cap the copy was being written";
  EXPECT_TRUE(rig.mOriginal->mReceived.Equals(expected));
  EXPECT_EQ(rig.mOriginal->mChunks, 40u);
  EXPECT_EQ(SizeOf(rig.mListener), expected.Length());
  EXPECT_FALSE(LostOf(rig.mListener));
  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  EXPECT_FALSE(copy);
  SettleQueue();
  bool exists = true;
  ASSERT_NS_SUCCEEDED(file->Exists(&exists));
  EXPECT_FALSE(exists) << "over the cap the file is deleted on the queue";
}

// giveUpBody(): nothing is copied from then on. A gate holds the queue, so the writes of the first chunks are still queued when it is said;
// more chunks come after. Not one makes the file, there is nothing to take, bodyLost is false, and the original listener got every chunk.
// Red on the old code: with no stop of the sink (JugglerBodySink::Stop), the queued writes make the file when the gate opens.
TEST_F(StealthJugglerBodyTee, TracedGiveUpBodyStopsTheCopy) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);
  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("givenup");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"givenup"_ns, UINT64_MAX));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);

  RefPtr<Gate> gate = new Gate();
  ASSERT_NS_SUCCEEDED(queue->Dispatch(NS_NewRunnableFunction("TestJugglerBodyTee gate", [gate] {
    MOZ_RELEASE_ASSERT(!NS_IsMainThread());
    gate->Wait();
  })));
  nsCString expected;
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 20; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
  }
  ASSERT_NS_SUCCEEDED(rig.mListener->GiveUpBody());
  for (uint32_t i = 20; i < 40; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, chunk, &offset));
  }
  RefPtr<JugglerBodyPromise> marker = InvokeAsync(queue, __func__, [] { return JugglerBodyPromise::CreateAndResolve(true, __func__); });
  ASSERT_NS_SUCCEEDED(NS_DispatchToMainThread(NS_NewRunnableFunction("TestJugglerBodyTee open the gate", [gate] { gate->Open(); })));
  Settled last;
  SpinUntilSettled(marker, &last);

  bool exists = true;
  ASSERT_NS_SUCCEEDED(file->Exists(&exists));
  EXPECT_FALSE(exists) << "no write queued before the give-up, nor any chunk after it, made the file";
  EXPECT_TRUE(rig.mOriginal->mReceived.Equals(expected)) << "the delivery is not the copy's";
  EXPECT_EQ(SizeOf(rig.mListener), expected.Length());
  EXPECT_FALSE(LostOf(rig.mListener));
  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  EXPECT_FALSE(copy);
}

// The last reference to a traced listener whose copy nobody took gives it up: the file is deleted on the queue.
// Red on the old code: a destructor that leaves the file.
TEST_F(StealthJugglerBodyTee, TracedDestructorGivesUpACopyNobodyTook) {
  nsCOMPtr<nsIFile> file = FileNamed("abandoned");
  {
    Rig rig = MakeRig();
    ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"abandoned"_ns, UINT64_MAX));
    RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
    Start(rig, request, nsIJugglerTracedListener::KEEP);
    uint64_t offset = 0;
    for (uint32_t i = 0; i < 20; i++) {
      ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, ChunkOf(i), &offset));
    }
    SettleQueue();
    bool exists = false;
    ASSERT_NS_SUCCEEDED(file->Exists(&exists));
    ASSERT_TRUE(exists) << "the writes made the file";
    rig.mListener = nullptr;
  }
  SettleQueue();
  bool exists = true;
  ASSERT_NS_SUCCEEDED(file->Exists(&exists));
  EXPECT_FALSE(exists);
}

// checkListenerChain() and onDataFinished() are the original listener's: an original that takes chunks off the main thread answers for
// itself (what it answers to the first, what it was told in the second), and one that does not is a failure (NS_ERROR_NO_INTERFACE) for the
// first and NS_OK for the second.
// Red on the old code: a traced listener that says it can be retargeted whatever the original is (the delivery thread would then be the
// one Firefox does not pick).
TEST_F(StealthJugglerBodyTee, TracedCheckListenerChainAndOnDataFinishedAreTheOriginals) {
  {
    Rig rig = MakeRig();  // RecordingListener: not an nsIThreadRetargetableStreamListener
    EXPECT_EQ(rig.mListener->CheckListenerChain(), NS_ERROR_NO_INTERFACE);
    EXPECT_EQ(rig.mListener->OnDataFinished(NS_ERROR_ABORT), NS_OK);
  }
  RefPtr<JugglerTestObserver> observer = new JugglerTestObserver();
  RefPtr<JugglerRetargetableListener> original = new JugglerRetargetableListener();
  RefPtr<JugglerTracedListener> listener;
  ASSERT_NS_SUCCEEDED(nsJugglerBodyTee::MakeTracedListener(observer, original, getter_AddRefs(listener)));
  EXPECT_EQ(listener->CheckListenerChain(), NS_OK);
  EXPECT_EQ(original->mChecks, 1u);
  original->mCheckAnswer = NS_ERROR_FAILURE;
  EXPECT_EQ(listener->CheckListenerChain(), NS_ERROR_FAILURE) << "the answer of the original, as it is";
  EXPECT_EQ(listener->OnDataFinished(NS_ERROR_ABORT), NS_OK);
  EXPECT_EQ(original->mFinished, 1u);
  EXPECT_EQ(original->mFinishedWith, NS_ERROR_ABORT);
  original->mFinishedAnswer = NS_ERROR_UNEXPECTED;
  EXPECT_EQ(listener->OnDataFinished(NS_OK), NS_ERROR_UNEXPECTED);
}

// OnDataAvailable on a thread that is not the main one (where a retargeted channel delivers): the chunks reach the original listener, which
// is told it is off the main thread, and the file has them in order. The wait is the event loop spinning until the promise of the thread
// settles; the thread is shut down after.
// Red on the old code: a listener that touches the main-thread-only state of the request off the main thread (a crash under the debug asserts).
TEST_F(StealthJugglerBodyTee, TracedChunksOnABackgroundThreadReachTheOriginalAndTheFile) {
  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("thread");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"thread"_ns, UINT64_MAX));
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);

  nsCOMPtr<nsIThread> thread;
  ASSERT_NS_SUCCEEDED(NS_NewNamedThread(nsDependentCString("JugglerTbt"), getter_AddRefs(thread)));
  RefPtr<JugglerBodyPromise::Private> done = new JugglerBodyPromise::Private(__func__);
  uint32_t failures = 0;
  nsCString expected;
  for (uint32_t i = 0; i < 300; i++) {
    expected.Append(ChunkOf(i));
  }
  // Raw pointers: the objects are the main thread's, and live until the thread is shut down.
  JugglerTracedListener* listener = rig.mListener.get();
  nsIRequest* rawRequest = request.get();
  ASSERT_NS_SUCCEEDED(thread->Dispatch(NS_NewRunnableFunction("TestJugglerBodyTee chunks", [listener, rawRequest, &failures, done] {
    MOZ_RELEASE_ASSERT(!NS_IsMainThread());
    uint64_t offset = 0;
    for (uint32_t i = 0; i < 300; i++) {
      nsCString chunk = ChunkOf(i);
      nsCOMPtr<nsIInputStream> stream;
      if (NS_FAILED(NS_NewCStringInputStream(getter_AddRefs(stream), chunk)) ||
          NS_FAILED(listener->OnDataAvailable(rawRequest, stream, offset, chunk.Length()))) {
        failures++;
      }
      offset += chunk.Length();
    }
    done->Resolve(true, __func__);
  })));
  Settled delivered;
  SpinUntilSettled(done, &delivered);
  ASSERT_NS_SUCCEEDED(thread->Shutdown());

  EXPECT_EQ(failures, 0u);
  EXPECT_TRUE(rig.mOriginal->mOffMainThread) << "the original listener was called off the main thread";
  EXPECT_EQ(rig.mOriginal->mChunks, 300u);
  EXPECT_TRUE(rig.mOriginal->mReceived.Equals(expected));
  EXPECT_EQ(SizeOf(rig.mListener), expected.Length());
  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  ASSERT_TRUE(copy);
  Settled finished;
  SpinUntilSettled(copy->FinishCopy(), &finished);
  EXPECT_TRUE(finished.mValue);
  EXPECT_TRUE(ReadFile(file).Equals(expected));
}

// route() works only inside onTracedStart: outside it, before the first start, between two and after the stop, it is NS_ERROR_UNEXPECTED; inside, an
// unknown mode is NS_ERROR_INVALID_ARG and leaves the mode as it was (FORWARD until the observer routes).
// Red on the old code: a route() that is accepted at any time (it would re-route a request in the middle of its body).
TEST_F(StealthJugglerBodyTee, TracedRouteWorksOnlyInsideAStart) {
  Rig rig = MakeRig();
  EXPECT_EQ(rig.mListener->Route(nsIJugglerTracedListener::KEEP), NS_ERROR_UNEXPECTED) << "before any start";
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  rig.mObserver->mAlsoTryAnUnknownMode = true;
  Start(rig, request, nsIJugglerTracedListener::DROP);
  EXPECT_EQ(rig.mObserver->mUnknownModeInStart, NS_ERROR_INVALID_ARG);
  EXPECT_EQ(rig.mObserver->mRouteInStart, NS_OK);
  EXPECT_EQ(rig.mListener->Route(nsIJugglerTracedListener::KEEP), NS_ERROR_UNEXPECTED) << "after the start";
  // the mode the observer gave is the one that applies
  uint64_t offset = 0;
  EXPECT_EQ(Chunk(rig.mListener, request, ChunkOf(1), &offset), NS_OK);
  EXPECT_EQ(rig.mOriginal->mChunks, 0u);
  ASSERT_NS_SUCCEEDED(rig.mListener->OnStopRequest(request, NS_OK));
  EXPECT_EQ(rig.mObserver->mRouteInStop, NS_ERROR_UNEXPECTED) << "inside the stop";
  EXPECT_EQ(rig.mListener->Route(nsIJugglerTracedListener::KEEP), NS_ERROR_UNEXPECTED) << "after the stop";
}

// The observer's answers to the start and to the stop are the traced listener's, as they are; the original listener is not called by either;
// the stop forgets the request (its chunks, if any came after, are FORWARD).
// Red on the old code: an answer that is swallowed or changed, or a request that is still KEEP after its stop.
TEST_F(StealthJugglerBodyTee, TracedStartAndStopGoToTheObserverOnly) {
  Rig rig = MakeRig();
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  rig.mObserver->mStartAnswer = NS_ERROR_ILLEGAL_VALUE;
  rig.mObserver->mMode = nsIJugglerTracedListener::KEEP;
  EXPECT_EQ(rig.mListener->OnStartRequest(request), NS_ERROR_ILLEGAL_VALUE);
  EXPECT_EQ(rig.mObserver->mStartedRequest, static_cast<nsIRequest*>(request.get()));
  rig.mOriginal->mAnswer = NS_ERROR_ABORT;
  uint64_t offset = 0;
  EXPECT_EQ(Chunk(rig.mListener, request, ChunkOf(2), &offset), NS_OK) << "KEEP";
  rig.mObserver->mStopAnswer = NS_ERROR_NOT_AVAILABLE;
  EXPECT_EQ(rig.mListener->OnStopRequest(request, NS_BINDING_ABORTED), NS_ERROR_NOT_AVAILABLE);
  EXPECT_EQ(rig.mObserver->mStoppedRequest, static_cast<nsIRequest*>(request.get()));
  EXPECT_EQ(rig.mObserver->mStopStatus, NS_BINDING_ABORTED);
  EXPECT_EQ(rig.mOriginal->mStarts, 0u);
  EXPECT_EQ(rig.mOriginal->mStops, 0u);
  EXPECT_EQ(Chunk(rig.mListener, request, ChunkOf(2), &offset), NS_ERROR_ABORT) << "forgotten at the stop: FORWARD";
  nsCOMPtr<nsIStreamListener> original;
  ASSERT_NS_SUCCEEDED(rig.mListener->GetOriginalListener(getter_AddRefs(original)));
  EXPECT_EQ(original.get(), static_cast<nsIStreamListener*>(rig.mOriginal.get()));
}

// takeBody() hands the copy over once: the second call is null. Nothing is copied after the first: a chunk that comes later reaches the
// original listener and not the file.
// Red on the old code: a second copy handed over, or a chunk written after the take.
TEST_F(StealthJugglerBodyTee, TracedTakeBodyIsGivenOnceAndNothingIsCopiedAfter) {
  Rig rig = MakeRig();
  nsCOMPtr<nsIFile> file = FileNamed("taken");
  ASSERT_NS_SUCCEEDED(rig.mListener->KeepBody(DirectoryOf(file), u"taken"_ns, UINT64_MAX));
  // keepBody is said once
  EXPECT_EQ(rig.mListener->KeepBody(DirectoryOf(file), u"other"_ns, UINT64_MAX), NS_ERROR_UNEXPECTED);
  RefPtr<JugglerFakeRequest> request = new JugglerFakeRequest();
  Start(rig, request, nsIJugglerTracedListener::KEEP);
  uint64_t offset = 0;
  const nsCString first = ChunkOf(5);
  ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, first, &offset));

  RefPtr<JugglerBodyCopy> copy = Take(rig.mListener);
  ASSERT_TRUE(copy);
  RefPtr<JugglerBodyCopy> again = Take(rig.mListener);
  EXPECT_FALSE(again) << "handed over once";

  const nsCString second = ChunkOf(6);
  ASSERT_NS_SUCCEEDED(Chunk(rig.mListener, request, second, &offset));
  nsCString both;
  both.Append(first);
  both.Append(second);
  EXPECT_TRUE(rig.mOriginal->mReceived.Equals(both));
  EXPECT_EQ(SizeOf(rig.mListener), first.Length() + second.Length()) << "still counted";
  Settled finished;
  SpinUntilSettled(copy->FinishCopy(), &finished);
  EXPECT_TRUE(finished.mValue);
  EXPECT_TRUE(ReadFile(file).Equals(first)) << "the chunk after the take is not in the file";
}
