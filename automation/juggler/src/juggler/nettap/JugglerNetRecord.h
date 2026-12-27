/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include "mozilla/Maybe.h"
#include "mozilla/Variant.h"
#include "nsIJugglerNetTap.h"
#include "nsString.h"
#include "nsTArray.h"
#include "prtime.h"

class nsIInputStream;
class nsITransportSecurityInfo;

// The four network events of the protocol that the tap says, as plain records: the main thread copies what a channel says
// into one, and the pipe's writer thread turns it into the text Juggler's JavaScript would have written
// (JSON.stringify of {method, params, sessionId}, protocol/Dispatcher.js), field for field in the order of
// NetworkObserver.js. Only thread-safe data: never a channel, a URI or a certificate.
//
// Strings marked "bytes" are the bytes of a header or of the status line: JavaScript reads each byte as one character
// (XPConnect), so they go out as the UTF-8 of that character. The others are UTF-8 and go out as they are.

namespace mozilla::juggler {

struct NetHeader {
  nsCString mName;   // bytes
  nsCString mValue;  // bytes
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

// securityDetails of a response.
struct NetSecurity {
  nsCString mProtocol;
  nsCString mSubjectName;
  nsCString mIssuer;
  double mValidFrom = 0;  // seconds
  double mValidTo = 0;
};

struct NetRequestFields {
  static constexpr char kName[] = "Network.requestWillBeSent";

  nsCString mUrl;
  nsCString mRedirectedFrom;  // empty: the request follows no other
  Maybe<nsCString> mPostData;
  nsTArray<NetHeader> mHeaders;
  nsCString mMethod;  // bytes
  nsCString mCause;
  nsCString mInternalCause;
};

struct NetResponseFields {
  static constexpr char kName[] = "Network.responseReceived";

  Maybe<NetSecurity> mSecurity;
  nsTArray<NetHeader> mInForce;   // visitResponseHeaders
  nsTArray<NetHeader> mReceived;  // visitOriginalResponseHeaders
  Maybe<nsCString> mRemoteAddress;
  Maybe<int32_t> mRemotePort;
  uint32_t mStatus = 0;
  nsCString mStatusText;  // bytes
  NetTiming mTiming;
  bool mFromCache = false;
  bool mFromServiceWorker = false;
};

struct NetFinishedFields {
  static constexpr char kName[] = "Network.requestFinished";

  PRTime mResponseEndTime = 0;
  uint64_t mTransferSize = 0;
  uint64_t mEncodedBodySize = 0;
  Maybe<nsCString> mProtocolVersion;  // bytes
};

struct NetFailedFields {
  static constexpr char kName[] = "Network.requestFailed";

  nsCString mErrorCode;  // void: null
};

using NetFields = Variant<NetRequestFields, NetResponseFields, NetFinishedFields, NetFailedFields>;

// What every event carries. A request has one, and its events differ in their fields only.
struct NetRecordHead {
  nsCString mSessionId;
  nsCString mRequestId;
  nsCString mFrameId;  // empty: the request has no frame. Written in the request event only.
  bool mLate = false;  // it happened before the client listened: kept by the client, announced by nobody
};

// Immutable once built: it is read on the writer thread while JavaScript may hold it on the main thread.
class JugglerNetRecord final : public nsIJugglerNetRecord {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIJUGGLERNETRECORD

  JugglerNetRecord(NetRecordHead&& aHead, NetFields&& aFields);

  // The protocol message.
  void Write(nsACString& aOut) const;

  // Gives the record to the pipe's writer thread, behind everything sent before it. Main thread only. In shadow mode it
  // is written in the shadow file and never on the pipe. Without a pipe (not yet connected, or stopped) it is dropped.
  void Send(bool aShadow);

 private:
  ~JugglerNetRecord() = default;

  const NetRecordHead mHead;
  const NetFields mFields;
};

// getSecurityDetails of NetworkObserver.js, on the main thread. Nothing: securityDetails is null. aTlsVersionNames has
// the name of each protocolVersion at its index.
Maybe<NetSecurity> ReadNetSecurity(nsITransportSecurityInfo* aSecurity, const nsTArray<nsCString>& aTlsVersionNames);

// readRequestPostData of NetworkObserver.js: the base64 of the upload stream of a channel, leaving the upload as it
// was. Nothing: no postData (no body, an empty one, one over 10 MB, or one that cannot be read).
Maybe<nsCString> ReadNetPostData(nsIInputStream* aUploadStream);

}  // namespace mozilla::juggler
