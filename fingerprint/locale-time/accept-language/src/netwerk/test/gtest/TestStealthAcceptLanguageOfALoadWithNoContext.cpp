/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The Accept-Language of a request that has no BrowsingContext (the request of
// a service worker or of a shared worker, the script of a service worker):
// HttpBaseChannel::Init has no context to ask for a language, so the header
// takes its value from the context of the request's principal. In a context
// whose pages declare a language of their own, the pages, navigator and Intl of
// its workers all speak it; the header of such a request has to speak it too,
// as the header of the page's own requests does.
//
// Every case makes the request as a channel with a web principal and no
// BrowsingContext (NS_NewChannel without a loading context), and reads the
// header from the channel. The header of the session is not written by hand: it
// is the header of a control channel of a context that has no page.
//
// The contexts are the tests' own: each test has a userContextId no other test
// uses, asserts that no page of it is alive before it makes its own, and
// detaches its pages when it ends. The one exception is the system principal's
// case, whose context is the default one (0): see the comment of that test.

#include "StealthAcceptLanguage.h"
#include "gtest/gtest.h"
#include "mozilla/Assertions.h"
#include "mozilla/BasePrincipal.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "mozilla/dom/BrowsingContext.h"
#include "mozilla/dom/BrowsingContextGroup.h"
#include "nsCOMPtr.h"
#include "nsContentUtils.h"
#include "nsIChannel.h"
#include "nsIContentPolicy.h"
#include "nsIHttpChannel.h"
#include "nsILoadInfo.h"
#include "nsIPrincipal.h"
#include "nsIURI.h"
#include "nsNetUtil.h"
#include "nsString.h"
#include "nsTArray.h"

namespace mozilla::net {

namespace {

using dom::BrowsingContext;
using dom::BrowsingContextGroup;

// The list the session declares, as the core writes it to intl.accept_languages
// and the launcher seeds the pages' field with.
constexpr char kSessionList[] = "it-IT, it, en-US, en";
constexpr char kGermanList[] = "de-DE, de, en-US, en";

// The contexts of this file. Nothing else in the gtests uses these ids.
constexpr uint32_t kControlContext = 9100;  // no page, ever
constexpr uint32_t kAgreeingContext = 9101;
constexpr uint32_t kUndeclaringContext = 9102;
constexpr uint32_t kSessionListContext = 9103;
constexpr uint32_t kDisagreeingContext = 9105;

// intl.accept_languages for the life of a test, put back as it was.
class AcceptLanguagesPref {
 public:
  explicit AcceptLanguagesPref(const char* aList)
      : mHadUserValue(Preferences::HasUserValue(kPref)) {
    if (mHadUserValue) {
      Preferences::GetCString(kPref, mUserValue, PrefValueKind::User);
    }
    Preferences::SetCString(kPref, aList);
  }
  ~AcceptLanguagesPref() {
    if (mHadUserValue) {
      Preferences::SetCString(kPref, mUserValue);
    } else {
      Preferences::ClearUser(kPref);
    }
  }
  AcceptLanguagesPref(const AcceptLanguagesPref&) = delete;
  AcceptLanguagesPref& operator=(const AcceptLanguagesPref&) = delete;

 private:
  static constexpr const char* kPref = "intl.accept_languages";
  bool mHadUserValue;
  nsCString mUserValue;
};

// juggler.locale.override for the life of a test: what seeds the language field
// of a page when it attaches.
class SessionDeclarationPref {
 public:
  explicit SessionDeclarationPref(const char* aList) {
    Preferences::SetCString("juggler.locale.override", aList);
  }
  ~SessionDeclarationPref() {
    Preferences::ClearUser("juggler.locale.override");
  }
  SessionDeclarationPref(const SessionDeclarationPref&) = delete;
  SessionDeclarationPref& operator=(const SessionDeclarationPref&) = delete;
};

// How many pages of the context are alive, as a service worker's reading
// counts them: top-level, content, not discarded, same user context and same
// private browsing id (0).
uint32_t LivePagesOf(uint32_t aUserContextId) {
  nsTArray<RefPtr<BrowsingContextGroup>> groups;
  BrowsingContextGroup::GetAllGroups(groups);
  uint32_t count = 0;
  for (const RefPtr<BrowsingContextGroup>& group : groups) {
    for (const RefPtr<BrowsingContext>& top : group->Toplevels()) {
      if (top->IsDiscarded() || !top->IsContent()) {
        continue;
      }
      const OriginAttributes& attrs = top->OriginAttributesRef();
      if (attrs.mUserContextId == aUserContextId &&
          attrs.mPrivateBrowsingId == 0) {
        count++;
      }
    }
  }
  return count;
}

// A top-level page of a context, with no window (as
// TestStealthContainerTimezone.cpp makes them), detached when the test ends.
class Page {
 public:
  // aLanguage null: the field stays as attaching seeded it.
  Page(uint32_t aUserContextId, const char* aLanguage) {
    BrowsingContext::CreateDetachedOptions options;
    options.windowless = true;
    mTop = BrowsingContext::CreateDetached(
        nullptr, nullptr, nullptr, u""_ns, BrowsingContext::Type::Content,
        options);
    OriginAttributes attrs;
    attrs.mUserContextId = aUserContextId;
    MOZ_ALWAYS_SUCCEEDS(mTop->SetOriginAttributes(attrs));
    mTop->EnsureAttached();
    if (aLanguage) {
      // After attaching, which seeds the field.
      nsCString language(aLanguage);
      MOZ_ALWAYS_SUCCEEDS(mTop->SetLanguageOverride(language));
    }
  }
  ~Page() {
    if (mTop && !mTop->IsDiscarded()) {
      mTop->Detach();
    }
  }
  Page(const Page&) = delete;
  Page& operator=(const Page&) = delete;

  BrowsingContext* Context() const { return mTop; }

 private:
  RefPtr<BrowsingContext> mTop;
};

RefPtr<BasePrincipal> WebPrincipalOf(uint32_t aUserContextId) {
  nsCOMPtr<nsIURI> uri;
  EXPECT_EQ(NS_NewURI(getter_AddRefs(uri), "http://example.test/"_ns), NS_OK);
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  return BasePrincipal::CreateContentPrincipal(uri, attrs);
}

// The Accept-Language of a request of `aPrincipal` with no BrowsingContext, as
// the channel holds it.
nsCString AcceptLanguageOf(nsIPrincipal* aPrincipal) {
  nsCOMPtr<nsIURI> uri;
  EXPECT_EQ(NS_NewURI(getter_AddRefs(uri), "http://example.test/"_ns), NS_OK);
  nsCOMPtr<nsIChannel> channel;
  EXPECT_EQ(NS_NewChannel(
                getter_AddRefs(channel), uri, aPrincipal,
                nsILoadInfo::SEC_ALLOW_CROSS_ORIGIN_SEC_CONTEXT_IS_NULL,
                nsIContentPolicy::TYPE_OTHER),
            NS_OK);
  nsCOMPtr<nsIHttpChannel> http = do_QueryInterface(channel);
  EXPECT_TRUE(http);
  nsCString value;
  if (http) {
    EXPECT_EQ(http->GetRequestHeader("Accept-Language"_ns, value), NS_OK);
  }
  return value;
}

// The header of a request of a context of no page: the session's, taken from a
// channel and not written by hand. Asserted to be what the session's list
// prepares to, so that the control means what it says.
nsCString SessionHeader() {
  EXPECT_EQ(LivePagesOf(kControlContext), 0u);
  RefPtr<BasePrincipal> principal = WebPrincipalOf(kControlContext);
  nsCString header = AcceptLanguageOf(principal.get());
  nsAutoCString prepared = StealthPrepareAcceptLanguages(kSessionList);
  EXPECT_FALSE(prepared.IsEmpty());
  EXPECT_TRUE(header.Equals(prepared))
      << "the session's header is `" << header.get() << "`, not `"
      << prepared.get() << "`";
  return header;
}

}  // namespace

// T1: the pages of a context agree on a language of their own; a request of its
// principal with no BrowsingContext carries it, prepared as the pages' own
// requests are, and not the session's.

TEST(StealthAcceptLanguageOfALoadWithNoContext,
     ARequestWithNoContextCarriesTheLanguageThePagesOfItsContextAgreeOn)
{
  AcceptLanguagesPref session(kSessionList);
  const nsCString sessionHeader = SessionHeader();
  ASSERT_EQ(LivePagesOf(kAgreeingContext), 0u);
  Page page(kAgreeingContext, kGermanList);

  RefPtr<BasePrincipal> principal = WebPrincipalOf(kAgreeingContext);
  const nsCString header = AcceptLanguageOf(principal.get());
  nsAutoCString german = StealthPrepareAcceptLanguages(kGermanList);
  EXPECT_TRUE(header.Equals(german))
      << "the request carries `" << header.get() << "`, the pages of its "
      << "context say `" << german.get() << "`";
  EXPECT_FALSE(header.Equals(sessionHeader))
      << "the request carries the session's header `" << header.get() << "`";
}

// T2: the pages of a context declare no language of their own (the field is
// empty after attaching): the request carries the session's.

TEST(StealthAcceptLanguageOfALoadWithNoContext,
     ARequestOfAContextWhosePagesDeclareNoLanguageCarriesTheSessions)
{
  AcceptLanguagesPref session(kSessionList);
  const nsCString sessionHeader = SessionHeader();
  ASSERT_EQ(LivePagesOf(kUndeclaringContext), 0u);
  Page page(kUndeclaringContext, "");
  ASSERT_TRUE(page.Context()->GetLanguageOverride().IsEmpty());

  RefPtr<BasePrincipal> principal = WebPrincipalOf(kUndeclaringContext);
  const nsCString header = AcceptLanguageOf(principal.get());
  EXPECT_TRUE(header.Equals(sessionHeader))
      << "the request carries `" << header.get() << "`, the session's is `"
      << sessionHeader.get() << "`";
}

// T3: the pages of a context carry the session's own list, as the product seeds
// them (juggler.locale.override, the list the core writes to
// intl.accept_languages too). The request is prepared from the field by the
// code of the pages' own requests and the session's header by the handler's:
// both give the same bytes.

TEST(StealthAcceptLanguageOfALoadWithNoContext,
     ARequestOfAContextWhosePagesCarryTheSessionsListSendsTheSameBytes)
{
  AcceptLanguagesPref session(kSessionList);
  SessionDeclarationPref declaration(kSessionList);
  const nsCString sessionHeader = SessionHeader();
  ASSERT_EQ(LivePagesOf(kSessionListContext), 0u);
  Page page(kSessionListContext, nullptr);
  // The page is seeded with the session's list, by attaching.
  ASSERT_TRUE(page.Context()->GetLanguageOverride().EqualsASCII(kSessionList));

  RefPtr<BasePrincipal> principal = WebPrincipalOf(kSessionListContext);
  const nsCString header = AcceptLanguageOf(principal.get());
  EXPECT_TRUE(header.Equals(sessionHeader))
      << "the request carries `" << header.get() << "`, the session's is `"
      << sessionHeader.get() << "`";
}

// T4: a request of the system principal carries the session's even where a page
// of its own user context (the default one, 0, whose origin attributes the
// system principal has) has a language: the system's requests (updates, OCSP,
// Remote Settings) are the browser's, not the page's.
//
// The default context is the one where this test cannot assert that no page is
// alive before it makes its own: other tests of the same process keep pages in
// it. The case holds the same either way (the system principal asks no page),
// and its page is detached as soon as the request is made.

TEST(StealthAcceptLanguageOfALoadWithNoContext,
     ARequestOfTheSystemCarriesTheSessionsEvenWhereAPageHasALanguage)
{
  AcceptLanguagesPref session(kSessionList);
  const nsCString sessionHeader = SessionHeader();
  nsCString header;
  {
    Page page(0, "de-DE, de");
    header = AcceptLanguageOf(nsContentUtils::GetSystemPrincipal());
  }
  EXPECT_TRUE(header.Equals(sessionHeader))
      << "the request carries `" << header.get() << "`, the session's is `"
      << sessionHeader.get() << "`";
}

// T5: the pages of a context disagree: nothing is agreed on, and the request
// carries the session's.

TEST(StealthAcceptLanguageOfALoadWithNoContext,
     PagesOfAContextThatDisagreeGiveTheSessions)
{
  AcceptLanguagesPref session(kSessionList);
  const nsCString sessionHeader = SessionHeader();
  ASSERT_EQ(LivePagesOf(kDisagreeingContext), 0u);
  Page german(kDisagreeingContext, "de-DE, de");
  Page french(kDisagreeingContext, "fr-FR, fr");

  RefPtr<BasePrincipal> principal = WebPrincipalOf(kDisagreeingContext);
  const nsCString header = AcceptLanguageOf(principal.get());
  EXPECT_TRUE(header.Equals(sessionHeader))
      << "the request carries `" << header.get() << "`, the session's is `"
      << sessionHeader.get() << "`";
}

}  // namespace mozilla::net
