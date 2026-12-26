/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthWindowsContentTypes.h"

#include "nsString.h"

namespace {

struct StealthContentType {
  const char* mExtension;  // lower case, without the dot
  const char* mContentType;
};

constexpr StealthContentType kWindowsContentTypes[] = {
#include "StealthWindowsContentTypes.inc"
};

}  // namespace

bool StealthContentTypeOfExtension(const nsACString& aExtension,
                                   nsACString& aContentType) {
  const bool dot = !aExtension.IsEmpty() && aExtension.First() == '.';
  const nsDependentCSubstring name = Substring(aExtension, dot ? 1 : 0);
  for (const StealthContentType& entry : kWindowsContentTypes) {
    if (name.LowerCaseEqualsASCII(entry.mExtension)) {
      aContentType.Assign(entry.mContentType);
      return true;
    }
  }
  return false;
}
