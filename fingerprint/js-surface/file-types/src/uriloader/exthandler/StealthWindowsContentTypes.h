/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef StealthWindowsContentTypes_h
#define StealthWindowsContentTypes_h

#include "nsStringFwd.h"

// The type Firefox on Windows reads for a file extension
// (HKEY_CLASSES_ROOT\.<extension>, "Content Type"), as a Windows 11 with no
// other software gives it. A browser that declares its machine answers with it
// instead of the tables of its host, which differ from system to system and
// from one installed program to the next, and reach the page as File.type.
//
// Returns false, leaving aContentType alone, where that Windows has no type: the
// lookup then goes on as it does there. As with the registry key, the extension
// may start with a dot and its case does not matter.
bool StealthContentTypeOfExtension(const nsACString& aExtension,
                                   nsACString& aContentType);

#endif
