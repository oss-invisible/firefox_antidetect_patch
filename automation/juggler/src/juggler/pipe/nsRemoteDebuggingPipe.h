/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include <cstdio>
#include <memory>
#include "nsCOMPtr.h"
#include "nsIRemoteDebuggingPipe.h"
#include "nsISerialEventTarget.h"
#include "nsString.h"
#include "nsThread.h"

namespace mozilla {

class nsRemoteDebuggingPipe final : public nsIRemoteDebuggingPipe {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIREMOTEDEBUGGINGPIPE

  static already_AddRefed<nsIRemoteDebuggingPipe> GetSingleton();
  nsRemoteDebuggingPipe();

  // The network tap (juggler/nettap). It builds its events on the writer thread, so that they go out in the order they
  // were given to it, between the messages of SendMessage. The pipe's global is main-thread state: a task for the writer
  // thread carries the pipe it writes to, taken on the main thread, and nothing off the main thread looks the pipe up.

  // Main thread. The pipe while it has a writer thread; null before Init and after Stop.
  static already_AddRefed<nsRemoteDebuggingPipe> Writable();
  // Main thread, on what Writable returned.
  nsISerialEventTarget* WriterThread() const { return mWriterThread; }
  // Writer thread only. For the network events of the tap and for SendMessage, and nothing else: a response to a command
  // of the client goes through SendMessage, never through the tap. The messages that are ready go out in one write.
  void WriteMessage(const nsACString& aMessage);
  // Writer thread only. A record of the tap in shadow mode: it goes to the shadow file and not on the pipe.
  void WriteShadow(const nsACString& aMessage);
  // Main thread. A file where every message of the pipe ("S" lines) and every record of the tap in shadow mode ("T"
  // lines) are appended, in order.
  static void SetShadow(const nsAString& aPath);

 private:
  void ReaderLoop();
  void ReceiveMessage(const nsCString& aMessage);
  void Disconnected();
  void Flush();
  void AppendShadow(char aSource, const nsACString& aMessage);
  ~nsRemoteDebuggingPipe();

  RefPtr<nsIRemoteDebuggingPipeClient> mClient;
  nsCOMPtr<nsIThread> mReaderThread;
  nsCOMPtr<nsIThread> mWriterThread;
  std::atomic<bool> m_terminated { false };

  // Writer thread only (mShadowPath and mShadow are also touched on the main thread while there is no writer thread).
  nsCString mBatch;
  bool mFlushPending = false;
  nsString mShadowPath;
  FILE* mShadow = nullptr;
};

}  // namespace mozilla
