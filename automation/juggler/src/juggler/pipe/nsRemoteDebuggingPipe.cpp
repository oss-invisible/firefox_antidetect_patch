/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "nsRemoteDebuggingPipe.h"

#include <cstring>
#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <stdio.h>
#include <unistd.h>
#include <sys/socket.h>
#endif

#include "mozilla/StaticPtr.h"
#include "nsIFile.h"
#include "nsISupportsPrimitives.h"
#include "nsThreadUtils.h"
#include "nsXPCOM.h"

namespace mozilla {

NS_IMPL_ISUPPORTS(nsRemoteDebuggingPipe, nsIRemoteDebuggingPipe)

namespace {

StaticRefPtr<nsRemoteDebuggingPipe> gPipe;

const size_t kWritePacketSize = 1 << 16;

#if defined(_WIN32)
HANDLE readHandle;
HANDLE writeHandle;
#else
const int readFD = 3;
const int writeFD = 4;
#endif

size_t ReadBytes(void* buffer, size_t size, bool exact_size)
{
    size_t bytesRead = 0;
    while (bytesRead < size) {
#if defined(_WIN32)
        DWORD sizeRead = 0;
        bool hadError = !ReadFile(readHandle, static_cast<char*>(buffer) + bytesRead,
            size - bytesRead, &sizeRead, nullptr);
#else
        int sizeRead = read(readFD, static_cast<char*>(buffer) + bytesRead,
            size - bytesRead);
        if (sizeRead < 0 && errno == EINTR)
            continue;
        bool hadError = sizeRead <= 0;
#endif
        if (hadError) {
            return 0;
        }
        bytesRead += sizeRead;
        if (!exact_size)
            break;
    }
    return bytesRead;
}

void WriteBytes(const char* bytes, size_t size)
{
    size_t totalWritten = 0;
    while (totalWritten < size) {
        size_t length = size - totalWritten;
        if (length > kWritePacketSize)
            length = kWritePacketSize;
#if defined(_WIN32)
        DWORD bytesWritten = 0;
        bool hadError = !WriteFile(writeHandle, bytes + totalWritten, static_cast<DWORD>(length), &bytesWritten, nullptr);
#else
        int bytesWritten = write(writeFD, bytes + totalWritten, length);
        if (bytesWritten < 0 && errno == EINTR)
            continue;
        bool hadError = bytesWritten <= 0;
#endif
        if (hadError)
            return;
        totalWritten += bytesWritten;
    }
}

}  // namespace

// static
already_AddRefed<nsIRemoteDebuggingPipe> nsRemoteDebuggingPipe::GetSingleton() {
  if (!gPipe) {
    gPipe = new nsRemoteDebuggingPipe();
  }
  return do_AddRef(gPipe);
}

nsRemoteDebuggingPipe::nsRemoteDebuggingPipe() = default;

nsRemoteDebuggingPipe::~nsRemoteDebuggingPipe() = default;

nsresult nsRemoteDebuggingPipe::Init(nsIRemoteDebuggingPipeClient* aClient) {
  MOZ_RELEASE_ASSERT(NS_IsMainThread(), "Remote debugging pipe must be used on the Main thread.");
  if (mClient) {
    return NS_ERROR_FAILURE;
  }
  mClient = aClient;

  MOZ_ALWAYS_SUCCEEDS(NS_NewNamedThread("Pipe Reader", getter_AddRefs(mReaderThread)));
  MOZ_ALWAYS_SUCCEEDS(NS_NewNamedThread("Pipe Writer", getter_AddRefs(mWriterThread)));

#if defined(_WIN32)
  // PW_PIPE_READ/PW_PIPE_WRITE are set by nsWindowsWMain.cpp from inherited
  // stdio FDs 3/4 (passed by Playwright via Node.js stdio array, then
  // forwarded by LauncherProcessWin.cpp to the browser child process).
  CHAR pipeReadStr[20] = {0};
  CHAR pipeWriteStr[20] = {0};
  GetEnvironmentVariableA("PW_PIPE_READ", pipeReadStr, 20);
  GetEnvironmentVariableA("PW_PIPE_WRITE", pipeWriteStr, 20);
  readHandle = reinterpret_cast<HANDLE>(static_cast<intptr_t>(atoi(pipeReadStr)));
  writeHandle = reinterpret_cast<HANDLE>(static_cast<intptr_t>(atoi(pipeWriteStr)));
#endif

  MOZ_ALWAYS_SUCCEEDS(mReaderThread->Dispatch(NewRunnableMethod(
      "nsRemoteDebuggingPipe::ReaderLoop",
      this, &nsRemoteDebuggingPipe::ReaderLoop), nsIThread::DISPATCH_NORMAL));
  return NS_OK;
}

nsresult nsRemoteDebuggingPipe::GetConnected(bool* aConnected) {
  // mClient is main-thread state; a reader elsewhere is told no, not crashed.
  if (!NS_IsMainThread()) {
    return NS_ERROR_NOT_SAME_THREAD;
  }
  *aConnected = !!mClient;
  return NS_OK;
}

nsresult nsRemoteDebuggingPipe::Stop() {
  MOZ_RELEASE_ASSERT(NS_IsMainThread(), "Remote debugging pipe must be used on the Main thread.");
  if (!mClient) {
    return NS_ERROR_FAILURE;
  }
  m_terminated = true;
  mClient = nullptr;
  // Cancel pending synchronous read.
#if defined(_WIN32)
  CancelIoEx(readHandle, nullptr);
  CloseHandle(readHandle);
  CloseHandle(writeHandle);
#else
  shutdown(readFD, SHUT_RDWR);
  shutdown(writeFD, SHUT_RDWR);
#endif
  mReaderThread->Shutdown();
  mReaderThread = nullptr;
  mWriterThread->Shutdown();
  mWriterThread = nullptr;
  if (mShadow) {
    fclose(mShadow);
    mShadow = nullptr;
  }
  return NS_OK;
}

void nsRemoteDebuggingPipe::ReaderLoop() {
  const size_t bufSize = 256 * 1024;
  std::vector<char> buffer;
  buffer.resize(bufSize);
  std::vector<char> line;
  while (!m_terminated) {
    size_t size = ReadBytes(buffer.data(), bufSize, false);
    if (!size) {
      nsCOMPtr<nsIRunnable> runnable = NewRunnableMethod<>(
          "nsRemoteDebuggingPipe::Disconnected",
          this, &nsRemoteDebuggingPipe::Disconnected);
      NS_DispatchToMainThread(runnable.forget());
      break;
    }
    size_t start = 0;
    size_t end = line.size();
    line.insert(line.end(), buffer.begin(), buffer.begin() + size);
    while (true) {
      for (; end < line.size(); ++end) {
        if (line[end] == '\0') {
          break;
        }
      }
      if (end == line.size()) {
        break;
      }
      if (end > start) {
        nsCString message;
        message.Append(line.data() + start, end - start);
        nsCOMPtr<nsIRunnable> runnable = NewRunnableMethod<nsCString>(
            "nsRemoteDebuggingPipe::ReceiveMessage",
            this, &nsRemoteDebuggingPipe::ReceiveMessage, std::move(message));
        NS_DispatchToMainThread(runnable.forget());
      }
      ++end;
      start = end;
    }
    if (start != 0 && start < line.size()) {
      memmove(line.data(), line.data() + start, line.size() - start);
    }
    line.resize(line.size() - start);
  }
}

void nsRemoteDebuggingPipe::ReceiveMessage(const nsCString& aMessage) {
  MOZ_RELEASE_ASSERT(NS_IsMainThread(), "Remote debugging pipe must be used on the Main thread.");
  if (mClient) {
    NS_ConvertUTF8toUTF16 utf16(aMessage);
    mClient->ReceiveMessage(utf16);
  }
}

void nsRemoteDebuggingPipe::Disconnected() {
  MOZ_RELEASE_ASSERT(NS_IsMainThread(), "Remote debugging pipe must be used on the Main thread.");
  if (mClient)
    mClient->Disconnected();
}

nsresult nsRemoteDebuggingPipe::SendMessage(const nsAString& aMessage) {
  MOZ_RELEASE_ASSERT(NS_IsMainThread(), "Remote debugging pipe must be used on the Main thread.");
  if (!mClient) {
    return NS_ERROR_FAILURE;
  }
  NS_ConvertUTF16toUTF8 utf8(aMessage);
  nsCOMPtr<nsIRunnable> runnable = NS_NewRunnableFunction(
      "nsRemoteDebuggingPipe::SendMessage",
      [self = RefPtr<nsRemoteDebuggingPipe>(this), message = std::move(utf8)] {
        self->WriteMessage(message);
      });
  MOZ_ALWAYS_SUCCEEDS(mWriterThread->Dispatch(runnable.forget(), nsIThread::DISPATCH_NORMAL));
  return NS_OK;
}

// static
already_AddRefed<nsRemoteDebuggingPipe> nsRemoteDebuggingPipe::Writable() {
  MOZ_ASSERT(NS_IsMainThread());
  RefPtr<nsRemoteDebuggingPipe> pipe;
  if (gPipe && gPipe->mWriterThread) {
    pipe = gPipe.get();
  }
  return pipe.forget();
}

// static
void nsRemoteDebuggingPipe::SetShadow(const nsAString& aPath) {
  MOZ_ASSERT(NS_IsMainThread());
  nsCOMPtr<nsIRemoteDebuggingPipe> pipe = GetSingleton();
  if (!gPipe->mWriterThread) {
    gPipe->mShadowPath = aPath;
    return;
  }
  nsCOMPtr<nsIRunnable> runnable = NS_NewRunnableFunction(
      "nsRemoteDebuggingPipe::SetShadow",
      [self = RefPtr<nsRemoteDebuggingPipe>(gPipe.get()), path = nsString(aPath)] { self->mShadowPath = path; });
  (void)gPipe->mWriterThread->Dispatch(runnable.forget(), nsIThread::DISPATCH_NORMAL);
}

void nsRemoteDebuggingPipe::WriteShadow(const nsACString& aMessage) { AppendShadow('T', aMessage); }

// The messages that are ready go out in one write: the flush runs behind every message already waiting on the writer
// thread, and waits for nothing else.
void nsRemoteDebuggingPipe::WriteMessage(const nsACString& aMessage) {
  AppendShadow('S', aMessage);
  mBatch.Append(aMessage);
  mBatch.Append('\0');
  if (mFlushPending) {
    return;
  }
  mFlushPending = true;
  nsCOMPtr<nsIRunnable> flush =
      NewRunnableMethod("nsRemoteDebuggingPipe::Flush", this, &nsRemoteDebuggingPipe::Flush);
  if (NS_FAILED(NS_DispatchToCurrentThread(flush.forget()))) {
    Flush();
  }
}

void nsRemoteDebuggingPipe::Flush() {
  mFlushPending = false;
  const nsCString batch = std::move(mBatch);
  WriteBytes(batch.Data(), batch.Length());
}

void nsRemoteDebuggingPipe::AppendShadow(char aSource, const nsACString& aMessage) {
  if (mShadowPath.IsEmpty()) {
    return;
  }
  if (!mShadow) {
    nsCOMPtr<nsIFile> file;
    if (NS_FAILED(NS_NewLocalFile(mShadowPath, getter_AddRefs(file))) ||
        NS_FAILED(file->OpenANSIFileDesc("ab", &mShadow))) {
      mShadow = nullptr;
      return;
    }
  }
  fputc(aSource, mShadow);
  fputc('\t', mShadow);
  fwrite(aMessage.BeginReading(), 1, aMessage.Length(), mShadow);
  fputc('\n', mShadow);
  fflush(mShadow);
}

}  // namespace mozilla
