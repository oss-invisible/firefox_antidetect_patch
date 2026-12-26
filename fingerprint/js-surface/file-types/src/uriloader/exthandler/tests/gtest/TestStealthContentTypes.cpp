/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The type a file gets from its name (File.type) when the browser declares its
// machine (uriloader/exthandler/StealthWindowsContentTypes.h): Firefox's default
// entries, then the types of a clean Windows, then Firefox's extra entries, and
// never the tables of the host.

#include "gtest/gtest.h"

#include "mozilla/Preferences.h"
#include "mozilla/gtest/MozAssertions.h"
#include "nsCOMPtr.h"
#include "nsIMIMEService.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"

#ifdef XP_WIN
#  include "nsIWindowsRegKey.h"
#  include "nsComponentManagerUtils.h"
#else
#  include <stdio.h>
#  include "nsDirectoryServiceDefs.h"
#  include "nsDirectoryServiceUtils.h"
#  include "nsIFile.h"
#endif

using mozilla::Preferences;

namespace {

constexpr char kSeedPref[] = "zoom.stealth.fpp.hw_seed";
// An extension no Windows knows: a type for it can only come from the host.
constexpr char kProbeExtension[] = "stealthprobe";
constexpr char kHostType[] = "application/x-stealth-host";

nsCString TypeOf(const char* aExtension) {
  nsAutoCString type;
  nsCOMPtr<nsIMIMEService> mime = do_GetService("@mozilla.org/mime;1");
  EXPECT_TRUE(mime);
  if (!mime || NS_FAILED(mime->GetTypeFromExtension(
                   nsDependentCString(aExtension), type))) {
    type.Truncate();
  }
  return type;
}

// Teaches the host the type of kProbeExtension, where Firefox reads it: a
// mime.types file of the user on Linux, the user's classes on Windows.
class HostType {
 public:
  HostType() {
#ifdef XP_WIN
    nsCOMPtr<nsIWindowsRegKey> key = Classes();
    nsCOMPtr<nsIWindowsRegKey> probe;
    EXPECT_NS_SUCCEEDED(key->CreateChild(u".stealthprobe"_ns,
                                         nsIWindowsRegKey::ACCESS_ALL,
                                         getter_AddRefs(probe)));
    EXPECT_NS_SUCCEEDED(probe->WriteStringValue(
        u"Content Type"_ns, NS_ConvertASCIItoUTF16(kHostType)));
#else
    EXPECT_NS_SUCCEEDED(
        NS_GetSpecialDirectory(NS_OS_TEMP_DIR, getter_AddRefs(mFile)));
    EXPECT_NS_SUCCEEDED(mFile->AppendNative("stealthprobe.mime.types"_ns));
    nsAutoCString path;
    EXPECT_NS_SUCCEEDED(mFile->GetNativePath(path));
    FILE* file = fopen(path.get(), "w");
    EXPECT_TRUE(file);
    if (file) {
      fprintf(file, "%s %s\n", kHostType, kProbeExtension);
      fclose(file);
    }
    Preferences::SetCString("helpers.private_mime_types_file", path);
#endif
  }

  ~HostType() {
#ifdef XP_WIN
    Classes()->RemoveChild(u".stealthprobe"_ns);
#else
    Preferences::ClearUser("helpers.private_mime_types_file");
    mFile->Remove(false);
#endif
  }

 private:
#ifdef XP_WIN
  static nsCOMPtr<nsIWindowsRegKey> Classes() {
    nsCOMPtr<nsIWindowsRegKey> key =
        do_CreateInstance("@mozilla.org/windows-registry-key;1");
    EXPECT_NS_SUCCEEDED(key->Create(nsIWindowsRegKey::ROOT_KEY_CURRENT_USER,
                                    u"Software\\Classes"_ns,
                                    nsIWindowsRegKey::ACCESS_ALL));
    return key;
  }
#else
  nsCOMPtr<nsIFile> mFile;
#endif
};

class StealthContentTypes : public ::testing::Test {
 protected:
  void TearDown() override { Preferences::ClearUser(kSeedPref); }
};

}  // namespace

TEST_F(StealthContentTypes, TheTablesOfTheHostAreNotRead)
{
  HostType host;

  // Without a declared machine the host answers, as in stock Firefox: the probe
  // does reach the lookup.
  EXPECT_STREQ(TypeOf(kProbeExtension).get(), kHostType);

  Preferences::SetInt(kSeedPref, 7);
  EXPECT_STREQ(TypeOf(kProbeExtension).get(), "");
}

TEST_F(StealthContentTypes, TheTypesFollowTheOrderOfFirefoxOnWindows)
{
  Preferences::SetInt(kSeedPref, 7);

  // A default entry wins over the table, which has audio/ogg.
  EXPECT_STREQ(TypeOf("ogg").get(), "application/ogg");
  // The table wins over the extra entries, which have application/zip.
  EXPECT_STREQ(TypeOf("zip").get(), "application/x-zip-compressed");
  EXPECT_STREQ(TypeOf("ZIP").get(), "application/x-zip-compressed");
  // An extra entry answers where that Windows has no type.
  EXPECT_STREQ(TypeOf("vtt").get(), "text/vtt");
  // Nothing answers: a clean Windows has no type for Markdown.
  EXPECT_STREQ(TypeOf("md").get(), "");
}
