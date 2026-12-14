/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The copy of a response body that Juggler keeps for Network.getResponseBody (juggler/bodytee): Mozilla's stream listener tee over the
// listener of a channel, writing to a file on one serial queue. The tests use the C++ side of the component (the MozPromises that the
// DOM promises of the XPCOM methods are made from), so no JavaScript runs. Every wait is the event loop spinning until a promise settles,
// never a time.
//
//   ChunksReachTheListenerEqualAndTheFileInOrder     the listener gets every chunk as it came; the file has them in order
//   FinishSettlesOnTheQueueAfterTheFileIsClosed      the promise of finish() is not settled before the queue closed the file
//   GiveUpStopsTheWritesAndTheFileGoesOnTheQueue     after giveUp() no byte is written, the file is deleted, finish() says false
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

 private:
  ~RecordingListener() = default;
};

NS_IMPL_ISUPPORTS(RecordingListener, nsIStreamListener, nsIRequestObserver)

NS_IMETHODIMP RecordingListener::OnStartRequest(nsIRequest*) { return NS_OK; }

NS_IMETHODIMP RecordingListener::OnStopRequest(nsIRequest*, nsresult) { return NS_OK; }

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
  return NS_OK;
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

  // <folder>/page/<name>: neither the folder of the test nor `page` is there when the copy opens, as the folder of a page is not there
  // when its first body arrives.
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

  // One chunk of the channel, handed to the tee: the stream is the channel's, the tee gives the listener its own stream over it.
  static void Feed(nsIStreamListener* aTee, const nsCString& aChunk, uint64_t* aOffset) {
    nsCOMPtr<nsIInputStream> stream;
    ASSERT_NS_SUCCEEDED(NS_NewCStringInputStream(getter_AddRefs(stream), aChunk));
    ASSERT_NS_SUCCEEDED(aTee->OnDataAvailable(nullptr, stream, *aOffset, aChunk.Length()));
    *aOffset += aChunk.Length();
  }

  RefPtr<JugglerBodyCopy> Open(nsIFile* aFile, nsIStreamListener* aListener) {
    RefPtr<JugglerBodyCopy> copy;
    EXPECT_NS_SUCCEEDED(nsJugglerBodyTee::OpenCopy(PathOf(aFile), aListener, getter_AddRefs(copy)));
    return copy;
  }

  nsCOMPtr<nsIFile> mFolder;
};

}  // namespace

// 2,000 chunks of 1 to 700 bytes go through the tee: the listener gets each one equal, and the file, written on the queue, has the same
// bytes in the same order. The folder of the file (two levels, none of them there) is made by the first write.
// Red on the old code: with the queue of the writes not serial (a target that runs events in parallel, as the stream transport
// service's pool does: Queue() in nsJugglerBodyTee.cpp), the write events of one copy overlap and the file comes out out of order or short.
TEST_F(StealthJugglerBodyTee, ChunksReachTheListenerEqualAndTheFileInOrder) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);
  nsCOMPtr<nsISerialEventTarget> again = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue == again) << "the queue of the browser is one";

  nsCOMPtr<nsIFile> file = FileNamed("chunks");
  RefPtr<RecordingListener> listener = new RecordingListener();
  RefPtr<JugglerBodyCopy> copy = Open(file, listener);
  ASSERT_TRUE(copy);
  nsCOMPtr<nsIStreamListener> tee = copy->Listener();
  ASSERT_TRUE(tee);

  nsCString expected;
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 2000; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    Feed(tee, chunk, &offset);
  }
  ASSERT_EQ(listener->mChunks, 2000u);
  ASSERT_TRUE(listener->mReceived.Equals(expected)) << "the listener must get every chunk as it came";

  Settled finished;
  SpinUntilSettled(copy->FinishCopy(), &finished);
  ASSERT_TRUE(finished.mValue) << "every byte is on disk";
  ASSERT_TRUE(ReadFile(file).Equals(expected)) << "the file must have the bytes of the listener, in order";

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
// Red on the old code: with finish() resolved at once (on the main thread, before the close is queued: FinishCopy() in nsJugglerBodyTee.cpp),
// `openedWhenSettled` is false, and so is the removal on Windows.
TEST_F(StealthJugglerBodyTee, FinishSettlesOnTheQueueAfterTheFileIsClosed) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);
  nsCOMPtr<nsIFile> file = FileNamed("finish");
  RefPtr<RecordingListener> listener = new RecordingListener();
  RefPtr<JugglerBodyCopy> copy = Open(file, listener);
  ASSERT_TRUE(copy);
  nsCOMPtr<nsIStreamListener> tee = copy->Listener();
  ASSERT_TRUE(tee);

  nsCString expected;
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 200; i++) {
    nsCString chunk = ChunkOf(i);
    expected.Append(chunk);
    Feed(tee, chunk, &offset);
  }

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
  nsCOMPtr<nsIStreamListener> afterFinish = copy->Listener();
  EXPECT_EQ(afterFinish.get(), nullptr) << "the tee, and the original listener with it, is let go at finish()";
}

// giveUp(): no byte is written from then on, the file is deleted on the queue (after what was queued before), and finish() says false.
// The tee itself goes on: the listener gets the chunks that come after the give-up (the delivery is not the copy's). First a copy whose file
// exists (the writes ran) and is then given up: the file is deleted (closed first, or Windows refuses). Then a copy given up while its
// writes are still queued behind a gate, and fed more chunks after the give-up: not one of them makes a file.
// Red on the old code: with the stop of the writes missing (JugglerBodySink::Stop, and the `mStopped` and `mClosed` tests in Write()),
// the writes queued behind the gate and those after the give-up make the file again, and `exists` is true at the end.
TEST_F(StealthJugglerBodyTee, GiveUpStopsTheWritesAndTheFileGoesOnTheQueue) {
  nsCOMPtr<nsISerialEventTarget> queue = nsJugglerBodyTee::Queue();
  ASSERT_TRUE(queue);

  // a copy whose file exists
  {
    nsCOMPtr<nsIFile> file = FileNamed("existing");
    RefPtr<RecordingListener> listener = new RecordingListener();
    RefPtr<JugglerBodyCopy> copy = Open(file, listener);
    ASSERT_TRUE(copy);
    nsCOMPtr<nsIStreamListener> tee = copy->Listener();
    ASSERT_TRUE(tee);
    uint64_t offset = 0;
    for (uint32_t i = 0; i < 50; i++) {
      Feed(tee, ChunkOf(i), &offset);
    }
    // The writes ran when a task queued after them did.
    Settled marker;
    SpinUntilSettled(InvokeAsync(queue, __func__, [] { return JugglerBodyPromise::CreateAndResolve(true, __func__); }), &marker);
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

  // a copy given up while its writes are queued, and fed after
  {
    nsCOMPtr<nsIFile> file = FileNamed("queued");
    RefPtr<RecordingListener> listener = new RecordingListener();
    RefPtr<JugglerBodyCopy> copy = Open(file, listener);
    ASSERT_TRUE(copy);
    nsCOMPtr<nsIStreamListener> tee = copy->Listener();
    ASSERT_TRUE(tee);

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
      Feed(tee, chunk, &offset);
    }
    RefPtr<JugglerBodyPromise> giveUp = copy->GiveUpCopy();
    nsCOMPtr<nsIStreamListener> afterGiveUp = copy->Listener();
    EXPECT_EQ(afterGiveUp.get(), nullptr) << "the tee is let go at giveUp()";
    for (uint32_t i = 50; i < 100; i++) {
      nsCString chunk = ChunkOf(i);
      expected.Append(chunk);
      Feed(tee, chunk, &offset);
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
    ASSERT_TRUE(listener->mReceived.Equals(expected)) << "the delivery is not the copy's: the listener got all 100 chunks";
    Settled finished;
    SpinUntilSettled(copy->FinishCopy(), &finished);
    ASSERT_FALSE(finished.mValue);
  }
}
