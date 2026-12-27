/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// A request the browser makes for a page carries the page's origin attributes:
// StealthGiveTheRequestItsContext gives a channel the browser has made the
// origin attributes of a page, and the language, the user agent and the offline
// state of their context. A load Mozilla gives no BrowsingContext, a worker's
// navigator.userAgent and a report's user_agent take the user agent their
// context declares.
//
// The cases of the helper make the channel as the browser makes its own (the
// system principal, no BrowsingContext), give it the attributes of a context,
// and read the channel before it is opened; the cases of a load make it with a
// page's principal and no loading node. No case opens a connection.

#include "HttpBaseChannel.h"
#include "StealthLoadContext.h"
#include "gtest/gtest.h"
#include "mozilla/BasePrincipal.h"
#include "mozilla/NullPrincipal.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "mozilla/net/StealthContextRequest.h"
#include "mozilla/net/rust_helper.h"
#include "nsCOMPtr.h"
#include "nsContentUtils.h"
#include "nsIChannel.h"
#include "nsIContentPolicy.h"
#include "nsIHttpChannel.h"
#include "nsILoadInfo.h"
#include "nsIPrincipal.h"
#include "nsIURI.h"
#include "nsNetUtil.h"
#include "nsQueryObject.h"
#include "nsString.h"

namespace mozilla::net {

namespace {

// The contexts of this file. Nothing else in the gtests uses these ids.
constexpr uint32_t kContext = 9111;
constexpr uint32_t kOtherContext = 9112;

constexpr char kSessionList[] = "it-IT, it, en-US, en";
constexpr char kGermanList[] = "de-DE, de, en-US, en";

// A pref for the life of a test, put back as it was.
class PrefOfTest {
 public:
  PrefOfTest(const char* aPref, const char* aValue)
      : mPref(aPref), mHadUserValue(Preferences::HasUserValue(aPref)) {
    if (mHadUserValue) {
      Preferences::GetCString(mPref, mUserValue, PrefValueKind::User);
    }
    Preferences::SetCString(mPref, aValue);
  }
  ~PrefOfTest() {
    if (mHadUserValue) {
      Preferences::SetCString(mPref, mUserValue);
    } else {
      Preferences::ClearUser(mPref);
    }
  }
  PrefOfTest(const PrefOfTest&) = delete;
  PrefOfTest& operator=(const PrefOfTest&) = delete;

 private:
  const char* mPref;
  bool mHadUserValue;
  nsCString mUserValue;
};

// A request as the browser makes its own: no page, no BrowsingContext, the
// origin attributes of no context.
nsCOMPtr<nsIChannel> ChannelOfTheBrowser() {
  nsCOMPtr<nsIURI> uri;
  EXPECT_EQ(NS_NewURI(getter_AddRefs(uri), "http://example.test/"_ns), NS_OK);
  nsCOMPtr<nsIChannel> channel;
  EXPECT_EQ(NS_NewChannel(
                getter_AddRefs(channel), uri,
                nsContentUtils::GetSystemPrincipal(),
                nsILoadInfo::SEC_ALLOW_CROSS_ORIGIN_SEC_CONTEXT_IS_NULL,
                nsIContentPolicy::TYPE_OTHER),
            NS_OK);
  return channel;
}

OriginAttributes PageOf(uint32_t aUserContextId) {
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  attrs.mPartitionKey.AssignLiteral(u"(http,example.test)");
  return attrs;
}

// The header as the channel holds it; void when it has none.
nsCString HeaderOf(nsIChannel* aChannel, const nsACString& aName) {
  nsCOMPtr<nsIHttpChannel> http = do_QueryInterface(aChannel);
  EXPECT_TRUE(http);
  nsCString value;
  if (!http || NS_FAILED(http->GetRequestHeader(aName, value))) {
    value.SetIsVoid(true);
  }
  return value;
}

RefPtr<BasePrincipal> WebPrincipalOf(uint32_t aUserContextId) {
  nsCOMPtr<nsIURI> uri;
  EXPECT_EQ(NS_NewURI(getter_AddRefs(uri), "http://example.test/"_ns), NS_OK);
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  return BasePrincipal::CreateContentPrincipal(uri, attrs);
}

RefPtr<NullPrincipal> NullPrincipalOf(uint32_t aUserContextId) {
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  return NullPrincipal::Create(attrs);
}

// A load of `aPrincipal` with no BrowsingContext.
nsCOMPtr<nsIChannel> LoadWithNoContextOf(nsIPrincipal* aPrincipal) {
  nsCOMPtr<nsIURI> uri;
  EXPECT_EQ(NS_NewURI(getter_AddRefs(uri), "http://example.test/"_ns), NS_OK);
  nsCOMPtr<nsIChannel> channel;
  EXPECT_EQ(NS_NewChannel(
                getter_AddRefs(channel), uri, aPrincipal,
                nsILoadInfo::SEC_ALLOW_CROSS_ORIGIN_SEC_CONTEXT_IS_NULL,
                nsIContentPolicy::TYPE_OTHER),
            NS_OK);
  return channel;
}

// The User-Agent of a channel once HttpBaseChannel has given it the user agent
// of its load, as it does before every send.
nsCString UserAgentOfTheLoad(nsIChannel* aChannel) {
  RefPtr<HttpBaseChannel> base = do_QueryObject(aChannel);
  EXPECT_TRUE(base);
  if (base) {
    EXPECT_EQ(base->SetDocshellUserAgentOverride(), NS_OK);
  }
  return HeaderOf(aChannel, "User-Agent"_ns);
}

// A list as Mozilla prepares intl.accept_languages before sending it.
nsAutoCString Prepared(const char* aList) {
  const nsAutoCString list(aList);
  nsAutoCString prepared;
  (void)rust_prepare_accept_languages(&list, &prepared);
  return prepared;
}

}  // namespace

TEST(StealthContextRequest,
     ARequestTheBrowserMakesForAPageCarriesThePagesOriginAttributes)
{
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();
  const OriginAttributes page = PageOf(kContext);

  StealthGiveTheRequestItsContext(channel, page);

  nsCOMPtr<nsILoadInfo> loadInfo = channel->LoadInfo();
  nsAutoCString expected;
  nsAutoCString carried;
  page.CreateSuffix(expected);
  loadInfo->GetOriginAttributes().CreateSuffix(carried);
  EXPECT_TRUE(carried.Equals(expected))
      << "the request carries `" << carried.get() << "`, the page's are `"
      << expected.get() << "`";
}

TEST(StealthContextRequest, TheRequestCarriesTheLanguageOfThePagesContext)
{
  PrefOfTest session("intl.accept_languages", kSessionList);
  nsAutoCString entry;
  entry.AppendPrintf("%u=%s", kContext, kGermanList);
  PrefOfTest languages("stealthfox.language.containers", entry.get());
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();
  const nsAutoCString german = Prepared(kGermanList);
  ASSERT_FALSE(german.IsEmpty());
  ASSERT_FALSE(HeaderOf(channel, "Accept-Language"_ns).Equals(german));

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  const nsCString header = HeaderOf(channel, "Accept-Language"_ns);
  EXPECT_TRUE(header.Equals(german))
      << "the request carries `" << header.get() << "`, its context says `"
      << german.get() << "`";
}

TEST(StealthContextRequest, TheRequestCarriesTheUserAgentOfThePagesContext)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 User-Agent: AgentOfTheContext/1.0 (one; two: 3)\n"
                      "9112 User-Agent: AgentOfAnother/1.0");
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  EXPECT_STREQ(HeaderOf(channel, "User-Agent"_ns).get(),
               "AgentOfTheContext/1.0 (one; two: 3)");
}

TEST(StealthContextRequest, TheRequestCarriesNoHeaderOfAClients)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 Authorization: Basic c2VjcmV0\n"
                      "9111 X-Of-A-Client: no\n"
                      "9111 Accept-Language: fr\n"
                      "9111 User-Agent: AgentOfTheContext/1.0");
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();
  const nsCString language = HeaderOf(channel, "Accept-Language"_ns);

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  EXPECT_TRUE(HeaderOf(channel, "Authorization"_ns).IsVoid());
  EXPECT_TRUE(HeaderOf(channel, "X-Of-A-Client"_ns).IsVoid());
  EXPECT_STREQ(HeaderOf(channel, "Accept-Language"_ns).get(), language.get());
}

TEST(StealthContextRequest, AContextThatSaysNothingKeepsTheHeadersOfTheChannel)
{
  PrefOfTest session("intl.accept_languages", kSessionList);
  nsAutoCString entry;
  entry.AppendPrintf("%u=%s", kOtherContext, kGermanList);
  PrefOfTest languages("stealthfox.language.containers", entry.get());
  PrefOfTest requests("stealthfox.requests.containers",
                      "9112 User-Agent: AgentOfAnother/1.0\n9112 !offline");
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();
  const nsCString agent = HeaderOf(channel, "User-Agent"_ns);
  const nsCString language = HeaderOf(channel, "Accept-Language"_ns);

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  EXPECT_STREQ(HeaderOf(channel, "User-Agent"_ns).get(), agent.get());
  EXPECT_STREQ(HeaderOf(channel, "Accept-Language"_ns).get(), language.get());
  nsresult status = NS_ERROR_UNEXPECTED;
  EXPECT_EQ(channel->GetStatus(&status), NS_OK);
  EXPECT_EQ(status, NS_OK);
}

TEST(StealthContextRequest, TheEntryOfAContextIsReadAfterTheOthers)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9112 User-Agent: AgentOfAnother/1.0\n9111 !offline");
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  nsresult status = NS_OK;
  EXPECT_EQ(channel->GetStatus(&status), NS_OK);
  EXPECT_EQ(status, NS_ERROR_OFFLINE);
}

TEST(StealthContextRequest, TheRequestOfAContextWithNoNetworkIsNotOpened)
{
  PrefOfTest requests("stealthfox.requests.containers", "9111 !offline");
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  // A channel with a failed status is not opened: AsyncOpen returns it.
  nsresult status = NS_OK;
  EXPECT_EQ(channel->GetStatus(&status), NS_OK);
  EXPECT_EQ(status, NS_ERROR_OFFLINE);
}

TEST(StealthContextRequest, TheUserAgentOfTheContextKeepsItsBytes)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 User-Agent: Agente/1.0 (citt\xc3\xa0)");
  nsCOMPtr<nsIChannel> channel = ChannelOfTheBrowser();

  StealthGiveTheRequestItsContext(channel, PageOf(kContext));

  EXPECT_STREQ(HeaderOf(channel, "User-Agent"_ns).get(),
               "Agente/1.0 (citt\xc3\xa0)");
}

TEST(StealthContextRequest,
     ALoadWithNoBrowsingContextHasTheUserAgentOfItsContext)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 User-Agent: AgentOfTheContext/1.0");
  RefPtr<BasePrincipal> web = WebPrincipalOf(kContext);
  RefPtr<NullPrincipal> opaque = NullPrincipalOf(kContext);

  nsCOMPtr<nsIChannel> ofAPage = LoadWithNoContextOf(web);
  nsCOMPtr<nsIChannel> ofAnOpaqueOrigin = LoadWithNoContextOf(opaque);

  EXPECT_STREQ(UserAgentOfTheLoad(ofAPage).get(), "AgentOfTheContext/1.0");
  EXPECT_STREQ(UserAgentOfTheLoad(ofAnOpaqueOrigin).get(),
               "AgentOfTheContext/1.0");
}

TEST(StealthContextRequest,
     ALoadOfTheBrowserOrOfAContextThatDeclaresNoneKeepsItsUserAgent)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 User-Agent: AgentOfTheContext/1.0");
  nsCOMPtr<nsIChannel> ofTheBrowser = ChannelOfTheBrowser();
  nsCOMPtr<nsILoadInfo> loadInfo = ofTheBrowser->LoadInfo();
  (void)loadInfo->SetOriginAttributes(PageOf(kContext));
  RefPtr<BasePrincipal> other = WebPrincipalOf(kOtherContext);
  nsCOMPtr<nsIChannel> ofAnotherContext = LoadWithNoContextOf(other);
  const nsCString ofTheSession = HeaderOf(ofTheBrowser, "User-Agent"_ns);
  ASSERT_FALSE(ofTheSession.IsEmpty());

  EXPECT_STREQ(UserAgentOfTheLoad(ofTheBrowser).get(), ofTheSession.get());
  EXPECT_STREQ(UserAgentOfTheLoad(ofAnotherContext).get(), ofTheSession.get());
}

TEST(StealthContextRequest, AUserAgentAPageWroteOnItsRequestStays)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 User-Agent: AgentOfTheContext/1.0");
  RefPtr<BasePrincipal> web = WebPrincipalOf(kContext);
  nsCOMPtr<nsIChannel> ofValue = LoadWithNoContextOf(web);
  nsCOMPtr<nsIChannel> ofEmpty = LoadWithNoContextOf(web);
  nsCOMPtr<nsIHttpChannel> withValue = do_QueryInterface(ofValue);
  nsCOMPtr<nsIHttpChannel> withEmpty = do_QueryInterface(ofEmpty);
  ASSERT_TRUE(withValue && withEmpty);
  ASSERT_EQ(withValue->SetRequestHeader("User-Agent"_ns,
                                        "AgentOfThePage/1.0"_ns, false),
            NS_OK);
  ASSERT_EQ(withEmpty->SetEmptyRequestHeader("User-Agent"_ns), NS_OK);

  EXPECT_STREQ(UserAgentOfTheLoad(ofValue).get(), "AgentOfThePage/1.0");
  EXPECT_STREQ(UserAgentOfTheLoad(ofEmpty).get(), "");
}

TEST(StealthContextRequest, TheUserAgentOfAPageIsTheOneItsContextDeclares)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "91110 User-Agent: AgentOfANearbyId/1.0\n"
                      "9111 User-Agent: AgentOfTheContext/1.0");
  RefPtr<BasePrincipal> web = WebPrincipalOf(kContext);
  RefPtr<NullPrincipal> opaque = NullPrincipalOf(kContext);
  RefPtr<BasePrincipal> other = WebPrincipalOf(kOtherContext);
  const nsAutoCString mozillas("Mozillas/1.0");

  EXPECT_STREQ(StealthUserAgentOfThePage(web, mozillas).get(),
               "AgentOfTheContext/1.0");
  EXPECT_STREQ(StealthUserAgentOfThePage(opaque, mozillas).get(),
               "AgentOfTheContext/1.0");
  EXPECT_STREQ(StealthUserAgentOfThePage(other, mozillas).get(),
               "Mozillas/1.0");
  EXPECT_STREQ(StealthUserAgentOfThePage(
                   nsContentUtils::GetSystemPrincipal(), mozillas)
                   .get(),
               "Mozillas/1.0");

  nsCString ofTheReport("Mozillas/1.0");
  StealthGiveTheReportItsUserAgent(web, ofTheReport);
  EXPECT_STREQ(ofTheReport.get(), "AgentOfTheContext/1.0");
}

TEST(StealthContextRequest,
     ALoadWithNoBrowsingContextOfAContextWithNoNetworkIsOffline)
{
  PrefOfTest requests("stealthfox.requests.containers", "9111 !offline");
  RefPtr<BasePrincipal> web = WebPrincipalOf(kContext);
  RefPtr<NullPrincipal> opaque = NullPrincipalOf(kContext);
  nsCOMPtr<nsIChannel> ofAPage = LoadWithNoContextOf(web);
  nsCOMPtr<nsIChannel> ofAnOpaqueOrigin = LoadWithNoContextOf(opaque);
  nsCOMPtr<nsILoadInfo> ofAPageInfo = ofAPage->LoadInfo();
  nsCOMPtr<nsILoadInfo> ofAnOpaqueOriginInfo = ofAnOpaqueOrigin->LoadInfo();

  EXPECT_TRUE(StealthIsOfflineForTheLoad(ofAPageInfo));
  EXPECT_TRUE(StealthIsOfflineForTheLoad(ofAnOpaqueOriginInfo));
}

TEST(StealthContextRequest,
     ALoadOfTheBrowserOrOfAContextWithANetworkIsNotOffline)
{
  PrefOfTest requests("stealthfox.requests.containers", "9111 !offline");
  nsCOMPtr<nsIChannel> ofTheBrowser = ChannelOfTheBrowser();
  nsCOMPtr<nsILoadInfo> ofTheBrowserInfo = ofTheBrowser->LoadInfo();
  (void)ofTheBrowserInfo->SetOriginAttributes(PageOf(kContext));
  RefPtr<BasePrincipal> other = WebPrincipalOf(kOtherContext);
  nsCOMPtr<nsIChannel> ofAnotherContext = LoadWithNoContextOf(other);
  nsCOMPtr<nsILoadInfo> ofAnotherContextInfo = ofAnotherContext->LoadInfo();

  EXPECT_FALSE(StealthIsOfflineForTheLoad(ofTheBrowserInfo));
  EXPECT_FALSE(StealthIsOfflineForTheLoad(ofAnotherContextInfo));
}

TEST(StealthContextRequest, APageOfAContextWithNoNetworkIsOfAnOfflineContext)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9112 User-Agent: Agente/2.0\n9111 !offline");
  RefPtr<BasePrincipal> web = WebPrincipalOf(kContext);
  RefPtr<NullPrincipal> opaque = NullPrincipalOf(kContext);

  EXPECT_TRUE(StealthIsOfAnOfflineContext(web, kContext));
  EXPECT_TRUE(StealthIsOfAnOfflineContext(opaque, kContext));
}

TEST(StealthContextRequest,
     TheBrowserOrAPageOfAContextWithANetworkIsNotOfAnOfflineContext)
{
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 !offline\n0 !offline\n9112 User-Agent: Agente/2.0");
  RefPtr<BasePrincipal> other = WebPrincipalOf(kOtherContext);

  EXPECT_FALSE(StealthIsOfAnOfflineContext(other, kOtherContext));
  EXPECT_FALSE(
      StealthIsOfAnOfflineContext(nsContentUtils::GetSystemPrincipal(), 0));
  EXPECT_FALSE(StealthIsOfAnOfflineContext(nullptr, kContext));
}

TEST(StealthContextRequest, AContextIsOfflineForAsLongAsItsEntrySaysSo)
{
  RefPtr<BasePrincipal> web = WebPrincipalOf(kContext);
  {
    PrefOfTest requests("stealthfox.requests.containers", "9111 !offline");
    EXPECT_TRUE(StealthIsOfAnOfflineContext(web, kContext));
  }
  PrefOfTest requests("stealthfox.requests.containers",
                      "9111 User-Agent: Agente/1.0");
  EXPECT_FALSE(StealthIsOfAnOfflineContext(web, kContext));
}

}  // namespace mozilla::net
