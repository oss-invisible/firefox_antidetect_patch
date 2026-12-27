/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "JugglerNetRecord.h"

#include <utility>

#include "double-conversion/double-conversion.h"
#include "mozilla/Base64.h"
#include "nsCOMPtr.h"
#include "nsICloneableInputStream.h"
#include "nsIInputStream.h"
#include "nsISeekableStream.h"
#include "nsITransportSecurityInfo.h"
#include "nsIX509Cert.h"
#include "nsIX509CertValidity.h"
#include "nsNetUtil.h"
#include "nsPrintfCString.h"
#include "nsReadableUtils.h"
#include "nsRemoteDebuggingPipe.h"
#include "nsThreadUtils.h"

namespace mozilla::juggler {

NS_IMPL_ISUPPORTS(JugglerNetRecord, nsIJugglerNetRecord)

namespace {

constexpr uint64_t kMaxPostDataBytes = 10 * 1024 * 1024;

// A string as JSON.stringify writes it: the same escapes, and everything else as it is.
void AppendString(nsACString& aOut, const nsACString& aValue, bool aBytes) {
  aOut.Append('"');
  for (const char *p = aValue.BeginReading(), *end = aValue.EndReading(); p != end; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    switch (c) {
      case '"':
        aOut.AppendLiteral("\\\"");
        break;
      case '\\':
        aOut.AppendLiteral("\\\\");
        break;
      case '\b':
        aOut.AppendLiteral("\\b");
        break;
      case '\f':
        aOut.AppendLiteral("\\f");
        break;
      case '\n':
        aOut.AppendLiteral("\\n");
        break;
      case '\r':
        aOut.AppendLiteral("\\r");
        break;
      case '\t':
        aOut.AppendLiteral("\\t");
        break;
      default:
        if (c < 0x20) {
          aOut.Append(nsPrintfCString("\\u%04x", static_cast<unsigned>(c)));
        } else if (aBytes && c >= 0x80) {
          aOut.Append(static_cast<char>(0xC0 | (c >> 6)));
          aOut.Append(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
          aOut.Append(static_cast<char>(c));
        }
    }
  }
  aOut.Append('"');
}

void AppendText(nsACString& aOut, const nsACString& aUtf8) { AppendString(aOut, aUtf8, false); }

void AppendBytes(nsACString& aOut, const nsACString& aBytes) { AppendString(aOut, aBytes, true); }

void AppendBool(nsACString& aOut, bool aValue) {
  if (aValue) {
    aOut.AppendLiteral("true");
  } else {
    aOut.AppendLiteral("false");
  }
}

// A number that is not an integer, as ECMAScript's Number::toString.
void AppendNumber(nsACString& aOut, double aValue) {
  char buffer[64];
  double_conversion::StringBuilder builder(buffer, sizeof(buffer));
  double_conversion::DoubleToStringConverter::EcmaScriptConverter().ToShortest(aValue, &builder);
  aOut.Append(builder.Finalize());
}

void AppendHeader(nsACString& aOut, const NetHeader& aHeader, bool& aFirst) {
  if (!aFirst) {
    aOut.Append(',');
  }
  aFirst = false;
  aOut.AppendLiteral("{\"name\":");
  AppendBytes(aOut, aHeader.mName);
  aOut.AppendLiteral(",\"value\":");
  AppendBytes(aOut, aHeader.mValue);
  aOut.Append('}');
}

bool SameName(const nsACString& aLeft, const nsACString& aRight) {
  return aLeft.Equals(aRight, nsCaseInsensitiveCStringComparator);
}

// receivedHeaders of NetworkObserver.js: a name whose value in force is what the server sent (its first line, or its
// lines joined) is listed line by line as received; the others as in force, after them.
void AppendReceivedHeaders(nsACString& aOut, const nsTArray<NetHeader>& aInForce,
                           const nsTArray<NetHeader>& aReceived) {
  nsTArray<nsCString> asReceived;
  for (const NetHeader& header : aInForce) {
    const bool byLine = header.mName.LowerCaseEqualsLiteral("set-cookie") ||
                        header.mName.LowerCaseEqualsLiteral("www-authenticate") ||
                        header.mName.LowerCaseEqualsLiteral("proxy-authenticate");
    const nsCString* first = nullptr;
    nsAutoCString joined;
    for (const NetHeader& line : aReceived) {
      if (!SameName(line.mName, header.mName)) {
        continue;
      }
      if (!first) {
        first = &line.mValue;
      } else if (byLine) {
        joined.Append('\n');
      } else {
        joined.AppendLiteral(", ");
      }
      joined.Append(line.mValue);
    }
    if (first && (header.mValue.Equals(*first) || header.mValue.Equals(joined))) {
      asReceived.AppendElement(header.mName);
    }
  }
  const auto isAsReceived = [&asReceived](const nsACString& aName) {
    for (const nsCString& name : asReceived) {
      if (SameName(name, aName)) {
        return true;
      }
    }
    return false;
  };
  aOut.Append('[');
  bool first = true;
  for (const NetHeader& line : aReceived) {
    if (isAsReceived(line.mName)) {
      AppendHeader(aOut, line, first);
    }
  }
  for (const NetHeader& header : aInForce) {
    if (!isAsReceived(header.mName)) {
      AppendHeader(aOut, header, first);
    }
  }
  aOut.Append(']');
}

void AppendParams(nsACString& aOut, const NetRecordHead& aHead, const NetRequestFields& aFields) {
  aOut.AppendLiteral("\"url\":");
  AppendText(aOut, aFields.mUrl);
  if (!aHead.mFrameId.IsEmpty()) {
    aOut.AppendLiteral(",\"frameId\":");
    AppendText(aOut, aHead.mFrameId);
  }
  // A request of the tap is never held for a route.
  aOut.AppendLiteral(",\"isIntercepted\":false,\"requestId\":");
  AppendText(aOut, aHead.mRequestId);
  if (!aFields.mRedirectedFrom.IsEmpty()) {
    aOut.AppendLiteral(",\"redirectedFrom\":");
    AppendText(aOut, aFields.mRedirectedFrom);
  }
  if (aFields.mPostData) {
    aOut.AppendLiteral(",\"postData\":");
    AppendText(aOut, *aFields.mPostData);
  }
  aOut.AppendLiteral(",\"headers\":[");
  bool first = true;
  for (const NetHeader& header : aFields.mHeaders) {
    AppendHeader(aOut, header, first);
  }
  aOut.AppendLiteral("],\"method\":");
  AppendBytes(aOut, aFields.mMethod);
  aOut.AppendLiteral(",\"cause\":");
  AppendText(aOut, aFields.mCause);
  aOut.AppendLiteral(",\"internalCause\":");
  AppendText(aOut, aFields.mInternalCause);
}

void AppendParams(nsACString& aOut, const NetRecordHead& aHead, const NetResponseFields& aFields) {
  aOut.AppendLiteral("\"requestId\":");
  AppendText(aOut, aHead.mRequestId);
  aOut.AppendLiteral(",\"securityDetails\":");
  if (aFields.mSecurity) {
    aOut.AppendLiteral("{\"protocol\":");
    AppendText(aOut, aFields.mSecurity->mProtocol);
    aOut.AppendLiteral(",\"subjectName\":");
    AppendText(aOut, aFields.mSecurity->mSubjectName);
    aOut.AppendLiteral(",\"issuer\":");
    AppendText(aOut, aFields.mSecurity->mIssuer);
    aOut.AppendLiteral(",\"validFrom\":");
    AppendNumber(aOut, aFields.mSecurity->mValidFrom);
    aOut.AppendLiteral(",\"validTo\":");
    AppendNumber(aOut, aFields.mSecurity->mValidTo);
    aOut.Append('}');
  } else {
    aOut.AppendLiteral("null");
  }
  aOut.AppendLiteral(",\"fromCache\":");
  AppendBool(aOut, aFields.mFromCache);
  aOut.AppendLiteral(",\"headers\":");
  AppendReceivedHeaders(aOut, aFields.mInForce, aFields.mReceived);
  if (aFields.mRemoteAddress) {
    aOut.AppendLiteral(",\"remoteIPAddress\":");
    AppendText(aOut, *aFields.mRemoteAddress);
  }
  if (aFields.mRemotePort) {
    aOut.AppendLiteral(",\"remotePort\":");
    aOut.AppendInt(*aFields.mRemotePort);
  }
  aOut.AppendLiteral(",\"status\":");
  aOut.AppendInt(aFields.mStatus);
  aOut.AppendLiteral(",\"statusText\":");
  AppendBytes(aOut, aFields.mStatusText);
  aOut.AppendLiteral(",\"timing\":{\"startTime\":");
  aOut.AppendInt(aFields.mTiming.mStart);
  aOut.AppendLiteral(",\"domainLookupStart\":");
  aOut.AppendInt(aFields.mTiming.mDomainLookupStart);
  aOut.AppendLiteral(",\"domainLookupEnd\":");
  aOut.AppendInt(aFields.mTiming.mDomainLookupEnd);
  aOut.AppendLiteral(",\"connectStart\":");
  aOut.AppendInt(aFields.mTiming.mConnectStart);
  aOut.AppendLiteral(",\"secureConnectionStart\":");
  aOut.AppendInt(aFields.mTiming.mSecureConnectionStart);
  aOut.AppendLiteral(",\"connectEnd\":");
  aOut.AppendInt(aFields.mTiming.mConnectEnd);
  aOut.AppendLiteral(",\"requestStart\":");
  aOut.AppendInt(aFields.mTiming.mRequestStart);
  aOut.AppendLiteral(",\"responseStart\":");
  aOut.AppendInt(aFields.mTiming.mResponseStart);
  aOut.AppendLiteral("},\"fromServiceWorker\":");
  AppendBool(aOut, aFields.mFromServiceWorker);
}

void AppendParams(nsACString& aOut, const NetRecordHead& aHead, const NetFinishedFields& aFields) {
  aOut.AppendLiteral("\"requestId\":");
  AppendText(aOut, aHead.mRequestId);
  aOut.AppendLiteral(",\"responseEndTime\":");
  aOut.AppendInt(aFields.mResponseEndTime);
  aOut.AppendLiteral(",\"transferSize\":");
  aOut.AppendInt(aFields.mTransferSize);
  aOut.AppendLiteral(",\"encodedBodySize\":");
  aOut.AppendInt(aFields.mEncodedBodySize);
  if (aFields.mProtocolVersion) {
    aOut.AppendLiteral(",\"protocolVersion\":");
    AppendBytes(aOut, *aFields.mProtocolVersion);
  }
}

void AppendParams(nsACString& aOut, const NetRecordHead& aHead, const NetFailedFields& aFields) {
  aOut.AppendLiteral("\"requestId\":");
  AppendText(aOut, aHead.mRequestId);
  aOut.AppendLiteral(",\"errorCode\":");
  if (aFields.mErrorCode.IsVoid()) {
    aOut.AppendLiteral("null");
  } else {
    AppendText(aOut, aFields.mErrorCode);
  }
}

}  // namespace

JugglerNetRecord::JugglerNetRecord(NetRecordHead&& aHead, NetFields&& aFields)
    : mHead(std::move(aHead)), mFields(std::move(aFields)) {}

NS_IMETHODIMP JugglerNetRecord::GetName(nsACString& aName) {
  mFields.match([&](const auto& aFields) { aName.AssignASCII(aFields.kName); });
  return NS_OK;
}

NS_IMETHODIMP JugglerNetRecord::GetRequestId(nsACString& aRequestId) {
  aRequestId = mHead.mRequestId;
  return NS_OK;
}

NS_IMETHODIMP JugglerNetRecord::GetFrameId(nsACString& aFrameId) {
  aFrameId = mHead.mFrameId;
  return NS_OK;
}

void JugglerNetRecord::Write(nsACString& aOut) const {
  mFields.match([&](const auto& aFields) {
    aOut.AssignLiteral("{\"method\":\"");
    aOut.AppendASCII(aFields.kName);
    aOut.AppendLiteral("\",\"params\":{");
    AppendParams(aOut, mHead, aFields);
    if (mHead.mLate) {
      aOut.AppendLiteral(",\"late\":true");
    }
    aOut.AppendLiteral("},\"sessionId\":");
    AppendText(aOut, mHead.mSessionId);
    aOut.Append('}');
  });
}

void JugglerNetRecord::Send(bool aShadow) {
  MOZ_ASSERT(NS_IsMainThread());
  RefPtr<nsRemoteDebuggingPipe> pipe = nsRemoteDebuggingPipe::Writable();
  if (!pipe) {
    return;
  }
  nsCOMPtr<nsISerialEventTarget> writer = pipe->WriterThread();
  RefPtr<JugglerNetRecord> self = this;
  nsCOMPtr<nsIRunnable> runnable =
      NS_NewRunnableFunction("JugglerNetRecord::Send", [self = std::move(self), pipe = std::move(pipe), aShadow] {
        nsAutoCString message;
        self->Write(message);
        if (aShadow) {
          pipe->WriteShadow(message);
        } else {
          pipe->WriteMessage(message);
        }
      });
  (void)writer->Dispatch(runnable.forget(), NS_DISPATCH_NORMAL);
}

Maybe<NetSecurity> ReadNetSecurity(nsITransportSecurityInfo* aSecurity, const nsTArray<nsCString>& aTlsVersionNames) {
  nsCOMPtr<nsIX509Cert> certificate;
  if (aSecurity) {
    (void)aSecurity->GetServerCert(getter_AddRefs(certificate));
  }
  if (!certificate) {
    return Nothing();
  }
  NetSecurity security;
  uint16_t version = 0;
  (void)aSecurity->GetProtocolVersion(&version);
  if (version < aTlsVersionNames.Length() && !aTlsVersionNames[version].IsEmpty()) {
    security.mProtocol = aTlsVersionNames[version];
  } else {
    security.mProtocol.AssignLiteral("<unknown>");
  }
  nsAutoString name;
  (void)certificate->GetCommonName(name);
  CopyUTF16toUTF8(name, security.mSubjectName);
  nsAutoString issuer;
  (void)certificate->GetIssuerCommonName(issuer);
  CopyUTF16toUTF8(issuer, security.mIssuer);
  PRTime notBefore = 0;
  PRTime notAfter = 0;
  nsCOMPtr<nsIX509CertValidity> validity;
  if (NS_SUCCEEDED(certificate->GetValidity(getter_AddRefs(validity))) && validity) {
    (void)validity->GetNotBefore(&notBefore);
    (void)validity->GetNotAfter(&notAfter);
  }
  // Two divisions, as in JavaScript: one by a million can round the last digit differently.
  security.mValidFrom = static_cast<double>(notBefore) / 1000.0 / 1000.0;
  security.mValidTo = static_cast<double>(notAfter) / 1000.0 / 1000.0;
  return Some(std::move(security));
}

Maybe<nsCString> ReadNetPostData(nsIInputStream* aUploadStream) {
  if (!aUploadStream) {
    return Nothing();
  }
  // Big streams cannot always be rewound: a clone is read where there can be one.
  nsCOMPtr<nsIInputStream> stream = aUploadStream;
  nsCOMPtr<nsICloneableInputStream> cloneable = do_QueryInterface(aUploadStream);
  if (cloneable && (NS_FAILED(cloneable->Clone(getter_AddRefs(stream))) || !stream)) {
    return Nothing();
  }
  nsCOMPtr<nsISeekableStream> seekable = do_QueryInterface(stream);
  int64_t previousOffset = -1;
  if (seekable) {
    (void)seekable->Tell(&previousOffset);
    (void)seekable->Seek(nsISeekableStream::NS_SEEK_SET, 0);
  }

  Maybe<nsCString> result;
  uint64_t available = 0;
  if (NS_SUCCEEDED(stream->Available(&available)) && available && available <= kMaxPostDataBytes) {
    nsCString bytes;
    uint64_t read = 0;
    nsCString encoded;
    if (NS_SUCCEEDED(NS_ReadInputStreamToString(stream, bytes, static_cast<int64_t>(available), &read)) &&
        read == available && NS_SUCCEEDED(Base64Encode(bytes, encoded))) {
      result.emplace(std::move(encoded));
    }
  }

  // Seeking locks a file: only when the upload was the stream read, and it was at its start.
  if (seekable && previousOffset == 0 && !cloneable) {
    (void)seekable->Seek(nsISeekableStream::NS_SEEK_SET, 0);
  }
  return result;
}

}  // namespace mozilla::juggler
