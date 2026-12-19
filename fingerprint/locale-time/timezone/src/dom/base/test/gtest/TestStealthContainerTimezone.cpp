/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The zone a context declares is the zone of its container (its userContextId)
// in every reading that has no field of its own to ask: the first realm of a
// popup, and a worker born while no page of its container is open
// (fingerprint/locale-time/timezone, fingerprint/locale-time/workers). The
// container's zones are the pref `stealthfox.timezone.containers`, written by
// Juggler: `<userContextId>=<IANA zone>` entries separated by `;`.

#include "StealthWorkerDeclaration.h"
#include "gtest/gtest.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "mozilla/RefPtr.h"
#include "mozilla/dom/BrowsingContext.h"
#include "mozilla/dom/StealthSessionDeclaration.h"
#include "mozilla/dom/WorkerLoadInfo.h"
#include "nsString.h"

// In the namespace itself, not by using-directives: this file shares a unified
// translation unit with others that have their own.
namespace mozilla::dom {

namespace {

// The session's zone and the containers' zones, as the core and Juggler write
// them, for the life of a test.
struct SessionZonePref {
  explicit SessionZonePref(const char* aZone) {
    Preferences::SetCString("juggler.timezone.override", aZone);
  }
  ~SessionZonePref() { Preferences::ClearUser("juggler.timezone.override"); }
};

struct ContainerZonesPref {
  explicit ContainerZonesPref(const char* aMap) {
    Preferences::SetCString("stealthfox.timezone.containers", aMap);
  }
  ~ContainerZonesPref() {
    Preferences::ClearUser("stealthfox.timezone.containers");
  }
};

// The zone a worker of container `aUserContextId` is born with, when its owner
// carries none.
nsString WorkerZoneOfContainer(uint32_t aUserContextId) {
  WorkerLoadInfo info;
  info.mOriginAttributes.mUserContextId = aUserContextId;
  StealthDeclareWorkerLanguageAndZone(info);
  return info.mTimezoneOverride;
}

// A context with no window, as BrowsingContext::CreateIndependent makes it
// (TestStealthNavigation.cpp does the same).
BrowsingContext::CreateDetachedOptions WindowlessOptions() {
  BrowsingContext::CreateDetachedOptions options;
  options.windowless = true;
  return options;
}

// A top-level context of container `aUserContextId`, with no opener.
already_AddRefed<BrowsingContext> CreateTop(uint32_t aUserContextId) {
  RefPtr<BrowsingContext> top = BrowsingContext::CreateDetached(
      nullptr, nullptr, nullptr, u""_ns, BrowsingContext::Type::Content,
      WindowlessOptions());
  OriginAttributes attrs;
  attrs.mUserContextId = aUserContextId;
  MOZ_ALWAYS_SUCCEEDS(top->SetOriginAttributes(attrs));
  top->EnsureAttached();
  return top.forget();
}

nsString DeclaredZoneOf(BrowsingContext* aContext) {
  nsString zone;
  GetDeclaredTimezone(aContext, zone);
  return zone;
}

}  // namespace

// T1: a worker born with no zone from its owner takes its container's.

TEST(StealthContainerTimezone, AWorkerWithNoOwnerZoneTakesItsContainersZone)
{
  SessionZonePref session("Europe/Rome");
  ContainerZonesPref containers("7=Asia/Tokyo;17=America/Phoenix");
  EXPECT_TRUE(WorkerZoneOfContainer(7).EqualsLiteral("Asia/Tokyo"));
  EXPECT_TRUE(WorkerZoneOfContainer(17).EqualsLiteral("America/Phoenix"));
  // Control: a container that has no entry (and "1" is not "17") falls to the
  // session's zone.
  EXPECT_TRUE(WorkerZoneOfContainer(1).EqualsLiteral("Europe/Rome"));
}

// T2: the zone of a top-level context whose own field is empty. The field is
// cleared after the context attaches, because attaching seeds it.

TEST(StealthContainerTimezone, APopupReadsItsOpenersZoneBeforeAnythingElse)
{
  SessionZonePref session("Europe/Rome");
  ContainerZonesPref containers("7=Asia/Tokyo");
  RefPtr<BrowsingContext> opener = CreateTop(0);
  nsString tokyo(u"Asia/Tokyo"_ns);
  ASSERT_EQ(opener->SetTimezoneOverride(tokyo), NS_OK);

  RefPtr<BrowsingContext> popup = BrowsingContext::CreateDetached(
      nullptr, opener, nullptr, u""_ns, BrowsingContext::Type::Content,
      WindowlessOptions());
  popup->EnsureAttached();
  // What the popup is born with is what its opener declares, not the session's.
  EXPECT_TRUE(popup->GetTimezoneOverride().EqualsLiteral("Asia/Tokyo"));
  // And an empty field reads the same.
  nsString empty;
  ASSERT_EQ(popup->SetTimezoneOverride(empty), NS_OK);
  EXPECT_TRUE(DeclaredZoneOf(popup).EqualsLiteral("Asia/Tokyo"));
}

TEST(StealthContainerTimezone, AContextWithNoOpenerReadsItsContainersZone)
{
  SessionZonePref session("Europe/Rome");
  ContainerZonesPref containers("7=Asia/Tokyo");
  RefPtr<BrowsingContext> top = CreateTop(7);
  EXPECT_TRUE(top->GetTimezoneOverride().EqualsLiteral("Asia/Tokyo"));
  nsString empty;
  ASSERT_EQ(top->SetTimezoneOverride(empty), NS_OK);
  EXPECT_TRUE(DeclaredZoneOf(top).EqualsLiteral("Asia/Tokyo"));
}

TEST(StealthContainerTimezone, AContextOfNoContainerEntryReadsTheSessionsZone)
{
  SessionZonePref session("Europe/Rome");
  ContainerZonesPref containers("7=Asia/Tokyo");
  RefPtr<BrowsingContext> top = CreateTop(1);
  nsString empty;
  ASSERT_EQ(top->SetTimezoneOverride(empty), NS_OK);
  EXPECT_TRUE(DeclaredZoneOf(top).EqualsLiteral("Europe/Rome"));
}

}  // namespace mozilla::dom
