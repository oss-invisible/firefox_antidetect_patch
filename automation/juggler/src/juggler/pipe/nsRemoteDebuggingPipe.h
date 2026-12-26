/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include <memory>
#include "nsCOMPtr.h"
#include "nsIRemoteDebuggingPipe.h"
#include "nsISerialEventTarget.h"
#include "nsThread.h"

namespace mozilla {

class nsRemoteDebuggingPipe final : public nsIRemoteDebuggingPipe {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIREMOTEDEBUGGINGPIPE

  static already_AddRefed<nsIRemoteDebuggingPipe> GetSingleton();
  nsRemoteDebuggingPipe();

  // The thread that writes to the pipe, null while there is no pipe. Main thread only.
  static already_AddRefed<nsISerialEventTarget> Writer();
  // One message of the protocol, UTF-8, with its terminator. Writer thread only.
  static void WriteMessage(const nsACString& aMessage);

 private:
  void ReaderLoop();
  void ReceiveMessage(const nsCString& aMessage);
  void Disconnected();
  ~nsRemoteDebuggingPipe();

  RefPtr<nsIRemoteDebuggingPipeClient> mClient;
  nsCOMPtr<nsIThread> mReaderThread;
  nsCOMPtr<nsIThread> mWriterThread;
  std::atomic<bool> m_terminated { false };
};

}  // namespace mozilla
