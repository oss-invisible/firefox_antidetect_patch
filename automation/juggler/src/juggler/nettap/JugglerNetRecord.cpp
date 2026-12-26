/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "JugglerNetRecord.h"

#include "mozilla/ErrorNames.h"
#include "nsIX509Cert.h"
#include "nsIX509CertValidity.h"
#include "nsPrintfCString.h"

namespace mozilla::juggler {

namespace {

// A JSON string as JSON.stringify writes it: the same escapes, and what is above ASCII left as it is. Header values, the method and the
// status text are bytes (each one a character, as XPConnect gives them to JavaScript): those go out as the UTF-8 of that character.
void AppendString(nsACString& aOut, const nsACString& aValue, bool aBytes) {
  aOut.Append('"');
  for (const char* p = aValue.BeginReading(), *end = aValue.EndReading(); p != end; ++p) {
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

void AppendText(nsACString& aOut, const nsACString& aValue) { AppendString(aOut, aValue, false); }

void AppendBytes(nsACString& aOut, const nsACString& aValue) { AppendString(aOut, aValue, true); }

void AppendBool(nsACString& aOut, bool aValue) {
  if (aValue) {
    aOut.AppendLiteral("true");
  } else {
    aOut.AppendLiteral("false");
  }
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

bool SameName(const nsACString& aLeft, const nsACString& aRight) { return aLeft.Equals(aRight, nsCaseInsensitiveCStringComparator); }

// receivedHeaders of NetworkObserver.js: a name whose value in force is what the server sent (its first line, or its lines joined) is
// listed line by line as received; the others as in force.
void AppendReceivedHeaders(nsACString& aOut, const nsTArray<NetHeader>& aInForce, const nsTArray<NetHeader>& aReceived) {
  nsTArray<nsCString> asReceived;
  for (const NetHeader& header : aInForce) {
    const bool byLine = header.mName.LowerCaseEqualsLiteral("set-cookie") || header.mName.LowerCaseEqualsLiteral("www-authenticate") ||
                        header.mName.LowerCaseEqualsLiteral("proxy-authenticate");
    const nsCString* first = nullptr;
    nsAutoCString joined;
    for (const NetHeader& line : aReceived) {
      if (!SameName(line.mName, header.mName)) {
        continue;
      }
      if (first) {
        if (byLine) {
          joined.Append('\n');
        } else {
          joined.AppendLiteral(", ");
        }
      } else {
        first = &line.mValue;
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
  bool none = true;
  for (const NetHeader& line : aReceived) {
    if (isAsReceived(line.mName)) {
      AppendHeader(aOut, line, none);
    }
  }
  for (const NetHeader& header : aInForce) {
    if (!isAsReceived(header.mName)) {
      AppendHeader(aOut, header, none);
    }
  }
  aOut.Append(']');
}

// getSecurityDetails of NetworkObserver.js.
void AppendSecurity(nsACString& aOut, nsITransportSecurityInfo* aSecurity) {
  nsCOMPtr<nsIX509Cert> certificate;
  if (aSecurity) {
    (void)aSecurity->GetServerCert(getter_AddRefs(certificate));
  }
  if (!certificate) {
    aOut.AppendLiteral("null");
    return;
  }
  uint16_t version = 0;
  (void)aSecurity->GetProtocolVersion(&version);
  aOut.AppendLiteral("{\"protocol\":");
  switch (version) {
    case nsITransportSecurityInfo::TLS_VERSION_1:
      aOut.AppendLiteral("\"TLS 1\"");
      break;
    case nsITransportSecurityInfo::TLS_VERSION_1_1:
      aOut.AppendLiteral("\"TLS 1.1\"");
      break;
    case nsITransportSecurityInfo::TLS_VERSION_1_2:
      aOut.AppendLiteral("\"TLS 1.2\"");
      break;
    case nsITransportSecurityInfo::TLS_VERSION_1_3:
      aOut.AppendLiteral("\"TLS 1.3\"");
      break;
    default:
      aOut.AppendLiteral("\"<unknown>\"");
  }
  nsAutoString name;
  (void)certificate->GetCommonName(name);
  aOut.AppendLiteral(",\"subjectName\":");
  AppendText(aOut, NS_ConvertUTF16toUTF8(name));
  nsAutoString issuer;
  (void)certificate->GetIssuerCommonName(issuer);
  aOut.AppendLiteral(",\"issuer\":");
  AppendText(aOut, NS_ConvertUTF16toUTF8(issuer));
  PRTime notBefore = 0;
  PRTime notAfter = 0;
  nsCOMPtr<nsIX509CertValidity> validity;
  if (NS_SUCCEEDED(certificate->GetValidity(getter_AddRefs(validity))) && validity) {
    (void)validity->GetNotBefore(&notBefore);
    (void)validity->GetNotAfter(&notAfter);
  }
  aOut.AppendLiteral(",\"validFrom\":");
  aOut.AppendFloat(static_cast<double>(notBefore) / 1000.0 / 1000.0);
  aOut.AppendLiteral(",\"validTo\":");
  aOut.AppendFloat(static_cast<double>(notAfter) / 1000.0 / 1000.0);
  aOut.Append('}');
}

void Begin(nsACString& aOut, const char* aMethod) {
  aOut.AssignLiteral("{\"method\":\"Network.");
  aOut.Append(aMethod);
  aOut.AppendLiteral("\",\"params\":{");
}

void End(nsACString& aOut, const nsACString& aSessionId) {
  aOut.AppendLiteral("},\"sessionId\":");
  AppendText(aOut, aSessionId);
  aOut.Append('}');
}

}  // namespace

void NetRequestRecord::Write(nsACString& aOut) const {
  Begin(aOut, "requestWillBeSent");
  aOut.AppendLiteral("\"url\":");
  AppendText(aOut, mUrl);
  if (!mFrameId.IsEmpty()) {
    aOut.AppendLiteral(",\"frameId\":");
    AppendText(aOut, mFrameId);
  }
  aOut.AppendLiteral(",\"isIntercepted\":");
  AppendBool(aOut, mIntercepted);
  aOut.AppendLiteral(",\"requestId\":");
  AppendText(aOut, mRequestId);
  if (!mRedirectedFrom.IsEmpty()) {
    aOut.AppendLiteral(",\"redirectedFrom\":");
    AppendText(aOut, mRedirectedFrom);
  }
  if (mPostData) {
    aOut.AppendLiteral(",\"postData\":");
    AppendText(aOut, *mPostData);
  }
  aOut.AppendLiteral(",\"headers\":[");
  bool none = true;
  for (const NetHeader& header : mHeaders) {
    AppendHeader(aOut, header, none);
  }
  aOut.AppendLiteral("],\"method\":");
  AppendBytes(aOut, mMethod);
  aOut.AppendLiteral(",\"cause\":");
  AppendText(aOut, mCause);
  aOut.AppendLiteral(",\"internalCause\":");
  AppendText(aOut, mInternalCause);
  End(aOut, mSessionId);
}

void NetResponseRecord::Write(nsACString& aOut) const {
  Begin(aOut, "responseReceived");
  aOut.AppendLiteral("\"requestId\":");
  AppendText(aOut, mRequestId);
  aOut.AppendLiteral(",\"securityDetails\":");
  AppendSecurity(aOut, mSecurity);
  aOut.AppendLiteral(",\"fromCache\":");
  AppendBool(aOut, mFromCache);
  aOut.AppendLiteral(",\"headers\":");
  AppendReceivedHeaders(aOut, mInForce, mReceived);
  if (mRemoteAddress) {
    aOut.AppendLiteral(",\"remoteIPAddress\":");
    AppendText(aOut, *mRemoteAddress);
  }
  if (mRemotePort) {
    aOut.AppendLiteral(",\"remotePort\":");
    aOut.AppendInt(*mRemotePort);
  }
  aOut.AppendLiteral(",\"status\":");
  aOut.AppendInt(mStatus);
  aOut.AppendLiteral(",\"statusText\":");
  AppendBytes(aOut, mStatusText);
  aOut.AppendLiteral(",\"timing\":{\"startTime\":");
  aOut.AppendInt(mTiming.mStart);
  aOut.AppendLiteral(",\"domainLookupStart\":");
  aOut.AppendInt(mTiming.mDomainLookupStart);
  aOut.AppendLiteral(",\"domainLookupEnd\":");
  aOut.AppendInt(mTiming.mDomainLookupEnd);
  aOut.AppendLiteral(",\"connectStart\":");
  aOut.AppendInt(mTiming.mConnectStart);
  aOut.AppendLiteral(",\"secureConnectionStart\":");
  aOut.AppendInt(mTiming.mSecureConnectionStart);
  aOut.AppendLiteral(",\"connectEnd\":");
  aOut.AppendInt(mTiming.mConnectEnd);
  aOut.AppendLiteral(",\"requestStart\":");
  aOut.AppendInt(mTiming.mRequestStart);
  aOut.AppendLiteral(",\"responseStart\":");
  aOut.AppendInt(mTiming.mResponseStart);
  aOut.AppendLiteral("},\"fromServiceWorker\":");
  AppendBool(aOut, mFromServiceWorker);
  End(aOut, mSessionId);
}

void NetFinishedRecord::Write(nsACString& aOut) const {
  Begin(aOut, "requestFinished");
  aOut.AppendLiteral("\"requestId\":");
  AppendText(aOut, mRequestId);
  aOut.AppendLiteral(",\"responseEndTime\":");
  aOut.AppendInt(mResponseEndTime);
  aOut.AppendLiteral(",\"transferSize\":");
  aOut.AppendInt(mTransferSize);
  aOut.AppendLiteral(",\"encodedBodySize\":");
  aOut.AppendInt(mEncodedBodySize);
  if (mProtocolVersion) {
    aOut.AppendLiteral(",\"protocolVersion\":");
    AppendBytes(aOut, *mProtocolVersion);
  }
  End(aOut, mSessionId);
}

void NetFailedRecord::Write(nsACString& aOut) const {
  Begin(aOut, "requestFailed");
  aOut.AppendLiteral("\"requestId\":");
  AppendText(aOut, mRequestId);
  // The names of Gecko's own codes are those of NetworkObserver.js; its names for certificate errors are not reproduced here.
  nsAutoCString error;
  GetErrorName(mStatus, error);
  aOut.AppendLiteral(",\"errorCode\":");
  AppendText(aOut, error);
  End(aOut, mSessionId);
}

}  // namespace mozilla::juggler
