/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The text of a record of the tap, byte for byte as JSON.stringify writes the message Juggler's JavaScript would have
// built from the same channel (protocol/Dispatcher.js, NetworkObserver.js).

#include <cstring>
#include <utility>

#include "gtest/gtest.h"
#include "JugglerNetRecord.h"
#include "mozilla/RefPtr.h"
#include "nsCOMPtr.h"
#include "nsIInputStream.h"
#include "nsStringStream.h"

using mozilla::Maybe;
using mozilla::juggler::JugglerNetRecord;
using mozilla::juggler::NetFailedFields;
using mozilla::juggler::NetFields;
using mozilla::juggler::NetFinishedFields;
using mozilla::juggler::NetHeader;
using mozilla::juggler::NetRecordHead;
using mozilla::juggler::NetRequestFields;
using mozilla::juggler::NetResponseFields;
using mozilla::juggler::ReadNetPostData;

namespace {

NetHeader Header(const char* aName, const char* aValue) {
  NetHeader header;
  header.mName.Assign(aName);
  header.mValue.Assign(aValue);
  return header;
}

NetRecordHead Head(const char* aSessionId, const char* aRequestId, const char* aFrameId) {
  NetRecordHead head;
  head.mSessionId.Assign(aSessionId);
  head.mRequestId.Assign(aRequestId);
  head.mFrameId.Assign(aFrameId);
  return head;
}

template <typename Fields>
RefPtr<JugglerNetRecord> Record(NetRecordHead&& aHead, Fields&& aFields) {
  return new JugglerNetRecord(std::move(aHead), NetFields(std::forward<Fields>(aFields)));
}

nsCString Json(const RefPtr<JugglerNetRecord>& aRecord) {
  nsCString json;
  aRecord->Write(json);
  return json;
}

}  // namespace

TEST(JugglerNetRecord, RequestEscapesAndReadsHeaderBytesAsLatin1)
{
  NetRequestFields fields;
  fields.mUrl.Assign("https://example.com/caf\xC3\xA9");
  fields.mRedirectedFrom.Assign("16");
  fields.mPostData.emplace();
  fields.mPostData->Assign("aGVsbG8=");
  fields.mHeaders.AppendElement(Header("X-Latin", "caf\xE9"));
  fields.mHeaders.AppendElement(Header("X-Quote", "say \"hi\" \\ bye"));
  fields.mHeaders.AppendElement(Header("X-Ctl", "\x01\x1f\x7f\t\b\f\n\r"));
  fields.mMethod.Assign("POST");
  fields.mCause.Assign("TYPE_FETCH");
  fields.mInternalCause.Assign("TYPE_FETCH");

  const RefPtr<JugglerNetRecord> record = Record(Head("1234-abc", "17", "mainframe-3"), std::move(fields));

  const char* expected =
      R"({"method":"Network.requestWillBeSent","params":{"url":"https://example.com/caf)"
      "\xC3\xA9"
      R"(","frameId":"mainframe-3","isIntercepted":false,"requestId":"17","redirectedFrom":"16","postData":"aGVsbG8=",)"
      R"("headers":[{"name":"X-Latin","value":"caf)"
      "\xC3\xA9"
      R"("},{"name":"X-Quote","value":"say \"hi\" \\ bye"},{"name":"X-Ctl","value":"\u0001\u001f)"
      "\x7f"
      R"(\t\b\f\n\r"}],"method":"POST","cause":"TYPE_FETCH","internalCause":"TYPE_FETCH"},"sessionId":"1234-abc"})";
  EXPECT_STREQ(expected, Json(record).get());

  nsAutoCString name;
  nsAutoCString requestId;
  nsAutoCString frameId;
  EXPECT_EQ(NS_OK, record->GetName(name));
  EXPECT_EQ(NS_OK, record->GetRequestId(requestId));
  EXPECT_EQ(NS_OK, record->GetFrameId(frameId));
  EXPECT_STREQ("Network.requestWillBeSent", name.get());
  EXPECT_STREQ("17", requestId.get());
  EXPECT_STREQ("mainframe-3", frameId.get());
}

TEST(JugglerNetRecord, RequestLeavesOutWhatIsUndefined)
{
  NetRequestFields fields;
  fields.mUrl.Assign("https://example.com/");
  fields.mMethod.Assign("GET");
  fields.mCause.Assign("TYPE_IMAGE");
  fields.mInternalCause.Assign("TYPE_INTERNAL_IMAGE");

  EXPECT_STREQ(
      R"({"method":"Network.requestWillBeSent","params":{"url":"https://example.com/","isIntercepted":false,)"
      R"("requestId":"18","headers":[],"method":"GET","cause":"TYPE_IMAGE","internalCause":"TYPE_INTERNAL_IMAGE"},)"
      R"("sessionId":"s"})",
      Json(Record(Head("s", "18", ""), std::move(fields))).get());
}

TEST(JugglerNetRecord, ResponseKeepsTheLinesAsReceived)
{
  NetResponseFields fields;
  fields.mSecurity.emplace();
  fields.mSecurity->mProtocol.Assign("TLS 1.3");
  fields.mSecurity->mSubjectName.Assign("example.com");
  fields.mSecurity->mIssuer.Assign("R\xC3\xA9 CA");
  fields.mSecurity->mValidFrom = 1700000000123456.0 / 1000.0 / 1000.0;
  fields.mSecurity->mValidTo = 1800000000000000.0 / 1000.0 / 1000.0;
  // Set-Cookie and Cache-Control have their lines in force (joined), Server was changed by the browser.
  fields.mInForce.AppendElement(Header("Content-Type", "text/html"));
  fields.mInForce.AppendElement(Header("Set-Cookie", "a=1\nb=2"));
  fields.mInForce.AppendElement(Header("Cache-Control", "no-cache, no-store"));
  fields.mInForce.AppendElement(Header("Server", "changed"));
  fields.mReceived.AppendElement(Header("server", "orig"));
  fields.mReceived.AppendElement(Header("set-cookie", "a=1"));
  fields.mReceived.AppendElement(Header("Set-Cookie", "b=2"));
  fields.mReceived.AppendElement(Header("Content-Type", "text/html"));
  fields.mReceived.AppendElement(Header("Cache-Control", "no-cache"));
  fields.mReceived.AppendElement(Header("cache-control", "no-store"));
  fields.mRemoteAddress.emplace();
  fields.mRemoteAddress->Assign("93.184.216.34");
  fields.mRemotePort.emplace(443);
  fields.mStatus = 200;
  fields.mStatusText.Assign("Fin\xE9");
  fields.mTiming.mStart = 1700000000000000;
  fields.mTiming.mDomainLookupStart = 1700000000000001;
  fields.mTiming.mDomainLookupEnd = 1700000000000002;
  fields.mTiming.mConnectStart = 1700000000000003;
  fields.mTiming.mSecureConnectionStart = 1700000000000004;
  fields.mTiming.mConnectEnd = 1700000000000005;
  fields.mTiming.mRequestStart = 1700000000000006;
  fields.mTiming.mResponseStart = 1700000000000007;
  fields.mFromServiceWorker = true;

  const char* expected =
      R"({"method":"Network.responseReceived","params":{"requestId":"17","securityDetails":{"protocol":"TLS 1.3",)"
      R"("subjectName":"example.com","issuer":"R)"
      "\xC3\xA9"
      R"( CA","validFrom":1700000000.123456,"validTo":1800000000},"fromCache":false,)"
      R"("headers":[{"name":"set-cookie","value":"a=1"},{"name":"Set-Cookie","value":"b=2"},)"
      R"({"name":"Content-Type","value":"text/html"},{"name":"Cache-Control","value":"no-cache"},)"
      R"({"name":"cache-control","value":"no-store"},{"name":"Server","value":"changed"}],)"
      R"("remoteIPAddress":"93.184.216.34","remotePort":443,"status":200,"statusText":"Fin)"
      "\xC3\xA9"
      R"(","timing":{"startTime":1700000000000000,"domainLookupStart":1700000000000001,)"
      R"("domainLookupEnd":1700000000000002,"connectStart":1700000000000003,"secureConnectionStart":1700000000000004,)"
      R"("connectEnd":1700000000000005,"requestStart":1700000000000006,"responseStart":1700000000000007},)"
      R"("fromServiceWorker":true},"sessionId":"s"})";
  EXPECT_STREQ(expected, Json(Record(Head("s", "17", "mainframe-3"), std::move(fields))).get());
}

TEST(JugglerNetRecord, ResponseFromCacheWithoutSecurityOrAddress)
{
  NetResponseFields fields;
  fields.mFromCache = true;
  // Two lines of one value: the value in force is neither the first line nor the lines joined.
  fields.mInForce.AppendElement(Header("Content-Length", "5"));
  fields.mReceived.AppendElement(Header("Content-Length", "7"));
  fields.mReceived.AppendElement(Header("Content-Length", "5"));

  EXPECT_STREQ(
      R"({"method":"Network.responseReceived","params":{"requestId":"19","securityDetails":null,"fromCache":true,)"
      R"("headers":[{"name":"Content-Length","value":"5"}],"status":0,"statusText":"",)"
      R"("timing":{"startTime":0,"domainLookupStart":0,"domainLookupEnd":0,"connectStart":0,"secureConnectionStart":0,)"
      R"("connectEnd":0,"requestStart":0,"responseStart":0},"fromServiceWorker":false},"sessionId":"s"})",
      Json(Record(Head("s", "19", ""), std::move(fields))).get());
}

TEST(JugglerNetRecord, ResponseListsEveryLineOfANameWhoseFirstLineIsInForce)
{
  NetResponseFields fields;
  // A header that takes one value only keeps the first line: both lines are listed as received.
  fields.mInForce.AppendElement(Header("Content-Length", "5"));
  fields.mReceived.AppendElement(Header("Content-Length", "5"));
  fields.mReceived.AppendElement(Header("Content-Length", "7"));

  EXPECT_STREQ(
      R"({"method":"Network.responseReceived","params":{"requestId":"20","securityDetails":null,"fromCache":false,)"
      R"("headers":[{"name":"Content-Length","value":"5"},{"name":"Content-Length","value":"7"}],"status":0,)"
      R"("statusText":"","timing":{"startTime":0,"domainLookupStart":0,"domainLookupEnd":0,"connectStart":0,)"
      R"("secureConnectionStart":0,"connectEnd":0,"requestStart":0,"responseStart":0},"fromServiceWorker":false},)"
      R"("sessionId":"s"})",
      Json(Record(Head("s", "20", ""), std::move(fields))).get());
}

TEST(JugglerNetRecord, Finished)
{
  NetFinishedFields fields;
  fields.mResponseEndTime = 1700000000999999;
  fields.mTransferSize = 123;
  fields.mEncodedBodySize = 45;
  fields.mProtocolVersion.emplace();
  fields.mProtocolVersion->Assign("h2");
  EXPECT_STREQ(
      R"({"method":"Network.requestFinished","params":{"requestId":"17","responseEndTime":1700000000999999,)"
      R"("transferSize":123,"encodedBodySize":45,"protocolVersion":"h2"},"sessionId":"s"})",
      Json(Record(Head("s", "17", ""), std::move(fields))).get());

  NetFinishedFields without;
  EXPECT_STREQ(
      R"({"method":"Network.requestFinished","params":{"requestId":"17","responseEndTime":0,"transferSize":0,)"
      R"("encodedBodySize":0},"sessionId":"s"})",
      Json(Record(Head("s", "17", ""), std::move(without))).get());
}

TEST(JugglerNetRecord, Failed)
{
  NetFailedFields fields;
  fields.mErrorCode.Assign("NS_ERROR_ABORT");
  EXPECT_STREQ(
      R"({"method":"Network.requestFailed","params":{"requestId":"17","errorCode":"NS_ERROR_ABORT"},"sessionId":"s"})",
      Json(Record(Head("s", "17", ""), std::move(fields))).get());

  NetFailedFields unknown;
  unknown.mErrorCode.SetIsVoid(true);
  EXPECT_STREQ(R"({"method":"Network.requestFailed","params":{"requestId":"17","errorCode":null},"sessionId":"s"})",
               Json(Record(Head("s", "17", ""), std::move(unknown))).get());
}

TEST(JugglerNetRecord, PostDataIsTheBase64OfABodyUpToTenMegabytes)
{
  constexpr uint32_t kLimit = 10 * 1024 * 1024;
  EXPECT_TRUE(ReadNetPostData(nullptr).isNothing());

  const auto read = [](nsCString&& aBody) {
    nsCOMPtr<nsIInputStream> stream;
    EXPECT_EQ(NS_OK, NS_NewCStringInputStream(getter_AddRefs(stream), std::move(aBody)));
    return ReadNetPostData(stream);
  };
  const auto bytes = [](uint32_t aLength) {
    nsCString body;
    body.SetLength(aLength);
    memset(body.BeginWriting(), 'a', aLength);
    return body;
  };
  EXPECT_TRUE(read(nsCString()).isNothing());
  EXPECT_TRUE(read(bytes(kLimit + 1)).isNothing());
  const Maybe<nsCString> largest = read(bytes(kLimit));
  ASSERT_TRUE(largest.isSome());
  EXPECT_EQ((kLimit + 2) / 3 * 4, largest->Length());

  // The upload is left as it was: a clone is read.
  nsCOMPtr<nsIInputStream> stream;
  ASSERT_EQ(NS_OK, NS_NewCStringInputStream(getter_AddRefs(stream), nsCString("hello")));
  const Maybe<nsCString> posted = ReadNetPostData(stream);
  ASSERT_TRUE(posted.isSome());
  EXPECT_STREQ("aGVsbG8=", posted->get());
  uint64_t available = 0;
  EXPECT_EQ(NS_OK, stream->Available(&available));
  EXPECT_EQ(5u, available);
}
