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
#include "mozilla/intl/StealthSessionPrefs.h"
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

// T3: the function of a string, and the edge cases of the map.

namespace {

nsString ZoneOf(const char* aMap, uint32_t aUserContextId, bool* aFound) {
  nsString zone;
  *aFound = intl::ContainerTimezone(nsDependentCString(aMap), aUserContextId,
                                    zone);
  return zone;
}

nsCString ChangedIds(const char* aBefore, const char* aAfter) {
  nsTArray<uint32_t> changed;
  intl::ContainerTimezoneChanges(nsDependentCString(aBefore),
                                 nsDependentCString(aAfter), changed);
  nsCString ids;
  for (uint32_t id : changed) {
    ids.AppendInt(id);
    ids.Append(',');
  }
  return ids;
}

}  // namespace

TEST(StealthContainerTimezone, AnIdMatchesWholeOrNotAtAll)
{
  bool found;
  EXPECT_TRUE(ZoneOf("12=Asia/Tokyo", 12, &found).EqualsLiteral("Asia/Tokyo"));
  EXPECT_TRUE(found);
  // "1" is not "12", and "2" is not either.
  ZoneOf("12=Asia/Tokyo", 1, &found);
  EXPECT_FALSE(found);
  ZoneOf("12=Asia/Tokyo", 2, &found);
  EXPECT_FALSE(found);
  ZoneOf("1=Asia/Tokyo;12=America/Phoenix", 12, &found);
  EXPECT_TRUE(found);
  EXPECT_TRUE(ZoneOf("1=Asia/Tokyo;12=America/Phoenix", 1, &found)
                  .EqualsLiteral("Asia/Tokyo"));
  // The default container.
  EXPECT_TRUE(ZoneOf("0=Europe/Rome", 0, &found).EqualsLiteral("Europe/Rome"));
  EXPECT_TRUE(found);
}

TEST(StealthContainerTimezone, AnEmptyMapAndAMissingEntryAnswerFalseAndLeaveTheZone)
{
  nsString zone(u"kept"_ns);
  EXPECT_FALSE(intl::ContainerTimezone(""_ns, 7, zone));
  EXPECT_TRUE(zone.EqualsLiteral("kept"));
  EXPECT_FALSE(intl::ContainerTimezone("8=Asia/Tokyo"_ns, 7, zone));
  EXPECT_TRUE(zone.EqualsLiteral("kept"));
}

TEST(StealthContainerTimezone, AMalformedEntryIsSkippedAndTheRestIsRead)
{
  bool found;
  const char* map =
      "=Asia/Tokyo;x=Asia/Tokyo;7;7=;5a=Asia/Tokyo;-5=Asia/Tokyo;"
      "4294967296=Asia/Tokyo;;9=America/Phoenix";
  for (uint32_t id : {5u, 7u, 4294967295u, 0u}) {
    ZoneOf(map, id, &found);
    EXPECT_FALSE(found) << id;
  }
  EXPECT_TRUE(ZoneOf(map, 9, &found).EqualsLiteral("America/Phoenix"));
  EXPECT_TRUE(found);
  // An entry whose zone is empty does not hide a later entry of the same id.
  EXPECT_TRUE(ZoneOf("7=;7=Asia/Tokyo", 7, &found).EqualsLiteral("Asia/Tokyo"));
  EXPECT_TRUE(found);
  // The largest id there is.
  EXPECT_TRUE(ZoneOf("4294967295=Asia/Tokyo", 4294967295u, &found)
                  .EqualsLiteral("Asia/Tokyo"));
  EXPECT_TRUE(found);
}

TEST(StealthContainerTimezone, TheFirstEntryOfAnIdWins)
{
  bool found;
  EXPECT_TRUE(ZoneOf("7=Asia/Tokyo;7=America/Phoenix", 7, &found)
                  .EqualsLiteral("Asia/Tokyo"));
  EXPECT_TRUE(found);
}

TEST(StealthContainerTimezone, TheChangedIdsAreThoseWhoseEntryDiffers)
{
  EXPECT_TRUE(ChangedIds("7=Asia/Tokyo;17=America/Phoenix",
                         "7=Asia/Tokyo;17=America/Phoenix")
                  .IsEmpty());
  // A zone changed, a container added, a container gone.
  EXPECT_TRUE(ChangedIds("7=Asia/Tokyo;17=America/Phoenix",
                         "7=Asia/Tokyo;17=Europe/Rome;3=Asia/Kolkata")
                  .EqualsLiteral("17,3,"));
  EXPECT_TRUE(ChangedIds("7=Asia/Tokyo", "").EqualsLiteral("7,"));
  EXPECT_TRUE(ChangedIds("", "7=Asia/Tokyo").EqualsLiteral("7,"));
  // "1" and "12" are two containers.
  EXPECT_TRUE(
      ChangedIds("12=Asia/Tokyo", "1=Asia/Tokyo").EqualsLiteral("12,1,"));
  // A malformed entry is no entry.
  EXPECT_TRUE(ChangedIds("7=Asia/Tokyo", "7=Asia/Tokyo;x=Europe/Rome").IsEmpty());
}

TEST(StealthContainerTimezone, AZoneInHandIsKeptThenTheContainersThenTheSessions)
{
  {
    SessionZonePref session("Europe/Rome");
    ContainerZonesPref containers("7=Asia/Tokyo");
    nsString zone(u"America/Phoenix"_ns);
    intl::OrContainerTimezone(7, zone);
    EXPECT_TRUE(zone.EqualsLiteral("America/Phoenix"));
    zone.Truncate();
    intl::OrContainerTimezone(7, zone);
    EXPECT_TRUE(zone.EqualsLiteral("Asia/Tokyo"));
    zone.Truncate();
    intl::OrContainerTimezone(1, zone);
    EXPECT_TRUE(zone.EqualsLiteral("Europe/Rome"));
  }
  // Nothing declared anywhere: empty, Mozilla's own path.
  nsString zone;
  intl::OrContainerTimezone(7, zone);
  EXPECT_TRUE(zone.IsEmpty());
}

}  // namespace mozilla::dom
