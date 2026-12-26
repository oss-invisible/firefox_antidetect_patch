/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#pragma once

#include "nsCOMPtr.h"
#include "nsIJugglerNetTap.h"

namespace mozilla::juggler {

// One instance in the parent process: it is also the redirect sink, which the
// necko sink helper asks the category manager for by contract id.
already_AddRefed<nsIJugglerNetTap> GetNetTapSingleton();

}  // namespace mozilla::juggler
