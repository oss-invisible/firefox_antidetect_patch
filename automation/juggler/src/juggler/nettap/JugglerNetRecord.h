/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include "mozilla/Maybe.h"
#include "nsCOMPtr.h"
#include "nsITransportSecurityInfo.h"
#include "nsString.h"
#include "nsTArray.h"
#include "prtime.h"

// The four network messages of the protocol, as plain records: the main thread copies the fields of a channel into one, and the pipe's
// writer thread turns it into the text Juggler's JavaScript would have said. Only thread-safe types: never a channel, never a URI.

namespace mozilla::juggler {

struct NetHeader {
  nsCString mName;
  nsCString mValue;
};

struct NetTiming {
  PRTime mStart = 0;
  PRTime mDomainLookupStart = 0;
  PRTime mDomainLookupEnd = 0;
  PRTime mConnectStart = 0;
  PRTime mSecureConnectionStart = 0;
  PRTime mConnectEnd = 0;
  PRTime mRequestStart = 0;
  PRTime mResponseStart = 0;
};

struct NetRequestRecord {
  nsCString mSessionId;
  nsCString mUrl;
  nsCString mFrameId;
  nsCString mRequestId;
  nsCString mRedirectedFrom;  // empty: the request follows no other
  Maybe<nsCString> mPostData;
  nsTArray<NetHeader> mHeaders;
  nsCString mMethod;
  nsCString mCause;
  nsCString mInternalCause;
  bool mIntercepted = false;

  void Write(nsACString& aOut) const;
};

struct NetResponseRecord {
  nsCString mSessionId;
  nsCString mRequestId;
  nsCOMPtr<nsITransportSecurityInfo> mSecurity;  // immutable and thread-safe: read on the writer thread
  nsTArray<NetHeader> mInForce;                  // visitResponseHeaders
  nsTArray<NetHeader> mReceived;                 // visitOriginalResponseHeaders
  Maybe<nsCString> mRemoteAddress;
  Maybe<int32_t> mRemotePort;
  uint32_t mStatus = 0;
  nsCString mStatusText;
  NetTiming mTiming;
  bool mFromCache = false;
  bool mFromServiceWorker = false;

  void Write(nsACString& aOut) const;
};

struct NetFinishedRecord {
  nsCString mSessionId;
  nsCString mRequestId;
  PRTime mResponseEndTime = 0;
  uint64_t mTransferSize = 0;
  uint64_t mEncodedBodySize = 0;
  Maybe<nsCString> mProtocolVersion;

  void Write(nsACString& aOut) const;
};

struct NetFailedRecord {
  nsCString mSessionId;
  nsCString mRequestId;
  nsresult mStatus = NS_OK;

  void Write(nsACString& aOut) const;
};

}  // namespace mozilla::juggler
