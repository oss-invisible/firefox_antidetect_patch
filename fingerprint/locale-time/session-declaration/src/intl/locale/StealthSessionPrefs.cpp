/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "mozilla/intl/StealthSessionPrefs.h"

#include "mozilla/StaticMutex.h"
#include "mozilla/StaticPrefs_juggler.h"
#include "mozilla/StaticPrefs_stealthfox.h"
#include "mozilla/ThreadLocal.h"
#include "mozilla/intl/OSPreferences.h"
#include "nsAtom.h"
#include "nsCharSeparatedTokenizer.h"
#include "nsReadableUtils.h"
#include "nsString.h"
#include "nsTArray.h"

namespace mozilla::intl {

void OrSessionLanguage(nsACString& aLanguage) {
  if (aLanguage.IsEmpty()) {
    auto declared = StaticPrefs::juggler_locale_override();
    aLanguage = *declared;
  }
}

void OrSessionTimezone(nsAString& aZone) {
  if (aZone.IsEmpty()) {
    auto declared = StaticPrefs::juggler_timezone_override();
    CopyUTF8toUTF16(*declared, aZone);
  }
}

// One entry of a container map: "<userContextId>=<value>", the value being the
// IANA zone of a container's zone map or the Accept-Language list of its
// language map.
struct ContainerEntry {
  uint32_t mUserContextId;
  nsCString mValue;
};

// The decimal id of an entry's key: digits only, and a value that fits.
static bool ParseUserContextId(const nsACString& aKey, uint32_t* aId) {
  if (aKey.IsEmpty()) {
    return false;
  }
  uint64_t value = 0;
  for (nsACString::size_type i = 0; i < aKey.Length(); ++i) {
    const char c = aKey.CharAt(i);
    if (c < '0' || c > '9') {
      return false;
    }
    value = value * 10 + uint64_t(c - '0');
    if (value > UINT32_MAX) {
      return false;
    }
  }
  *aId = uint32_t(value);
  return true;
}

// The well-formed entries of the map, in order, the first entry of an id only.
// The entries are separated by aSeparator; the value of an entry is all that
// follows the first "=", so it may hold "=" and the other separators of the
// kind of value.
static void ParseContainerEntries(const nsACString& aMap, char aSeparator,
                                  nsTArray<ContainerEntry>& aEntries) {
  nsCCharSeparatedTokenizer entries(aMap, aSeparator);
  while (entries.hasMoreTokens()) {
    const nsDependentCSubstring entry(entries.nextToken());
    const int32_t equals = entry.FindChar('=');
    if (equals <= 0 || size_t(equals) + 1 >= entry.Length()) {
      continue;
    }
    uint32_t id;
    if (!ParseUserContextId(Substring(entry, 0, equals), &id)) {
      continue;
    }
    bool seen = false;
    for (const ContainerEntry& known : aEntries) {
      seen |= known.mUserContextId == id;
    }
    if (!seen) {
      aEntries.AppendElement(
          ContainerEntry{id, nsCString(Substring(entry, equals + 1))});
    }
  }
}

bool ContainerTimezone(const nsACString& aMap, uint32_t aUserContextId,
                       nsAString& aZone) {
  nsTArray<ContainerEntry> entries;
  ParseContainerEntries(aMap, ';', entries);
  for (const ContainerEntry& entry : entries) {
    if (entry.mUserContextId == aUserContextId) {
      CopyUTF8toUTF16(entry.mValue, aZone);
      return true;
    }
  }
  return false;
}

bool ContainerLanguage(const nsACString& aMap, uint32_t aUserContextId,
                       nsACString& aLanguage) {
  nsTArray<ContainerEntry> entries;
  ParseContainerEntries(aMap, '|', entries);
  for (const ContainerEntry& entry : entries) {
    if (entry.mUserContextId == aUserContextId) {
      aLanguage.Assign(entry.mValue);
      return true;
    }
  }
  return false;
}

void ContainerTimezoneChanges(const nsACString& aBefore,
                              const nsACString& aAfter,
                              nsTArray<uint32_t>& aChanged) {
  aChanged.Clear();
  nsTArray<ContainerEntry> before;
  nsTArray<ContainerEntry> after;
  ParseContainerEntries(aBefore, ';', before);
  ParseContainerEntries(aAfter, ';', after);
  for (const ContainerEntry& entry : before) {
    const ContainerEntry* now = nullptr;
    for (const ContainerEntry& candidate : after) {
      if (candidate.mUserContextId == entry.mUserContextId) {
        now = &candidate;
      }
    }
    if (!now || !now->mValue.Equals(entry.mValue)) {
      aChanged.AppendElement(entry.mUserContextId);
    }
  }
  for (const ContainerEntry& entry : after) {
    if (!aChanged.Contains(entry.mUserContextId)) {
      bool inBefore = false;
      for (const ContainerEntry& candidate : before) {
        inBefore |= candidate.mUserContextId == entry.mUserContextId;
      }
      if (!inBefore) {
        aChanged.AppendElement(entry.mUserContextId);
      }
    }
  }
}

void OrContainerTimezone(uint32_t aUserContextId, nsAString& aZone) {
  if (aZone.IsEmpty()) {
    auto declared = StaticPrefs::stealthfox_timezone_containers();
    ContainerTimezone(*declared, aUserContextId, aZone);
  }
  OrSessionTimezone(aZone);
}

void OrContainerLanguage(uint32_t aUserContextId, nsACString& aLanguage) {
  if (aLanguage.IsEmpty()) {
    auto declared = StaticPrefs::stealthfox_locale_containers();
    ContainerLanguage(*declared, aUserContextId, aLanguage);
  }
  OrSessionLanguage(aLanguage);
}

void SessionLanguageTag(nsACString& aTag) {
  nsAutoCString list;
  OrSessionLanguage(list);
  PrimaryLanguageTag(list, aTag);
}

already_AddRefed<nsAtom> SessionLocaleLanguage() {
  nsAutoCString declared;
  SessionLanguageTag(declared);
  if (declared.IsEmpty()) {
    return nullptr;
  }
  ToLowerCase(declared);  // use lowercase for all language atoms
  return NS_Atomize(declared);
}

// STEALTHFOX (firefox-50): the regional settings of the machine the session
// declares, in place of this machine's: its language when one is declared,
// else what the operating system says. Only the INPUT changes; the rule in
// LocaleService::GetRegionalPrefsLocales, which keeps the app locale unless
// the regional language matches it, stays upstream's, because this is an
// en-US build and a real en-US build on a de-DE machine formats as en-US.
// Before, the input was the host's, so the same session gave en-GB on an
// en-GB machine and en-US on any other, in the main runtime's default locale
// (XPCLocale), the locales date and time inputs render with
// (GetWebExposedLocales, datetimebox.js) and AppDateTimeFormat.
bool StealthDeclaredRegionalPrefsLocales(nsTArray<nsCString>& aRetVal) {
  nsAutoCString declared;
  SessionLanguageTag(declared);
  if (declared.IsEmpty()) {
    return false;
  }
  aRetVal.Clear();
  aRetVal.AppendElement(declared);
  return true;
}

bool SystemLocalesFromDeclared(const nsACString& aDeclared,
                               nsTArray<nsCString>& aLocales) {
  aLocales.Clear();
  nsTArray<nsCString> tags;
  nsCCharSeparatedTokenizer tokens(aDeclared, ',');
  while (tokens.hasMoreTokens()) {
    nsAutoCString tag(tokens.nextToken());
    int32_t q = tag.FindChar(';');
    if (q >= 0) {
      tag.Truncate(q);
    }
    tag.Trim(" \t");
    if (!tag.IsEmpty()) {
      tags.AppendElement(tag);
    }
  }
  for (const auto& tag : tags) {
    bool stoodForByARegionalTag = false;
    if (tag.FindChar('-') < 0) {
      for (const auto& other : tags) {
        stoodForByARegionalTag |= other.Length() > tag.Length() &&
                                  other.CharAt(tag.Length()) == '-' &&
                                  StringBeginsWith(other, tag);
      }
    }
    if (!stoodForByARegionalTag && !aLocales.Contains(tag)) {
      aLocales.AppendElement(tag);
    }
  }
  return !aLocales.IsEmpty();
}

bool SessionSystemLocales(nsTArray<nsCString>& aLocales) {
  nsAutoCString declared;
  OrSessionLanguage(declared);
  return SystemLocalesFromDeclared(declared, aLocales);
}

bool SessionSystemLocale(nsACString& aLocale) {
  nsTArray<nsCString> locales;
  if (!SessionSystemLocales(locales)) {
    return false;
  }
  aLocale = locales[0];
  return true;
}

static MOZ_THREAD_LOCAL(nsAtom*) sWorkerLanguage;

static bool EnsureWorkerLanguageSlot() {
  static const bool sInitialized = sWorkerLanguage.init();
  return sInitialized;
}

void SetWorkerLocaleLanguage(const nsACString& aDeclared) {
  if (!EnsureWorkerLanguageSlot()) {
    return;
  }
  nsAutoCString tag;
  PrimaryLanguageTag(aDeclared, tag);
  if (tag.IsEmpty()) {
    sWorkerLanguage.set(nullptr);  // nothing declared: the thread has no language of its own
    return;
  }
  ToLowerCase(tag);  // use lowercase for all language atoms
  // Kept for the life of the process: the slot holds a bare pointer, and the
  // thread that wrote it may outlive any one reference. A handful of tags at
  // most (one per language a session declares). Reachable, never freed.
  static StaticMutex sMutex MOZ_UNANNOTATED;
  static nsTArray<RefPtr<nsAtom>>* sKept = new nsTArray<RefPtr<nsAtom>>();
  RefPtr<nsAtom> atom = NS_Atomize(tag);
  {
    StaticMutexAutoLock lock(sMutex);
    if (!sKept->Contains(atom)) {
      sKept->AppendElement(atom);
    }
  }
  sWorkerLanguage.set(atom);
}

nsAtom* WorkerLocaleLanguage() {
  return EnsureWorkerLanguageSlot() ? sWorkerLanguage.get() : nullptr;
}

void PrimaryLanguageTag(const nsACString& aList, nsACString& aTag) {
  aTag = aList;
  int32_t comma = aTag.FindChar(',');
  if (comma >= 0) {
    aTag.Truncate(comma);
  }
  aTag.Trim(" \t");
}

nsCString StealthPrimaryLanguageTag(const nsACString& aList) {
  nsCString tag;
  PrimaryLanguageTag(aList, tag);
  return tag;
}

}  // namespace mozilla::intl
