/* -*- Mode: C++; tab-width: 8; indent-tabs-mode: nil; c-basic-offset: 2 -*- */
/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef DOM_MEDIA_WEBSPEECH_SYNTH_STEALTHSPEECHVOICES_H_
#define DOM_MEDIA_WEBSPEECH_SYNTH_STEALTHSPEECHVOICES_H_

#include "mozilla/RefPtr.h"
#include "nsHashKeys.h"
#include "nsRefPtrHashtable.h"
#include "nsTArray.h"

class nsIObserver;

namespace mozilla::dom {

class SpeechSynthesis;
class SpeechSynthesisVoice;

// Voice list declared by the zoom.stealth.voices.list pref instead of read
// from the OS voice registry. Called from SpeechSynthesis::GetVoices after its
// fingerprint-resistance early return, with aResult already cleared.
//
// Returns false (and touches nothing) when the pref is empty: the caller then
// runs the native path. Returns true when the pref is non-empty: aResult and
// aCache (the caller's mVoiceCache) now hold the declared voices and the caller
// must return without consulting the registry.
bool StealthGetVoices(
    SpeechSynthesis* aSelf, nsTArray<RefPtr<SpeechSynthesisVoice>>& aResult,
    nsRefPtrHashtable<nsStringHashKey, SpeechSynthesisVoice>& aCache);

// `voiceschanged` for a change of the declared list, as a retail Firefox says it
// for a change of the voices of the system: Mozilla's own branch of
// SpeechSynthesis::Observe for the topic "synth-voices-changed", unchanged. The
// list is a pref, and a pref a content process receives is one message in one
// task of that process: the callback of the pref runs there, and the voices a
// handler reads (StealthGetVoices reads the pref at every call) are the new
// ones. No notice of ours crosses a process.
//
// StealthObserveDeclaredVoices: SpeechSynthesis calls it first in its
// constructor. The observer is kept weakly, once per object, and the one
// callback of the pref (registered by the first call) tells each observer that
// is still alive `Observe(nullptr, "synth-voices-changed", nullptr)`, the call
// the voice registry makes when the voices of the system change. An observer
// that is gone is dropped from the list at the next change.
void StealthObserveDeclaredVoices(nsIObserver* aObserver);

}  // namespace mozilla::dom

#endif  // DOM_MEDIA_WEBSPEECH_SYNTH_STEALTHSPEECHVOICES_H_
