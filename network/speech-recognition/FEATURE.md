# network/speech-recognition

Category: spoof
Prefs: network.trr.stealth.roads (the roads of the contexts, declared by platform/prefs and written by the Juggler), zoom.stealth.speech.available_first_ms, zoom.stealth.speech.available_ms
Test: the wrapper's e2e tests/test_speech_recognition_as_retail_e2e.py (the page against the record of retail Firefox 162 for Windows, with a catalogue of the models on the loopback and the proxies of the lab), and the gtests StealthRoute.* and StealthDeclaredTimes.*

## What it does

`SpeechRecognition.available({processLocally: true})`, `install()` and `start()` can make Firefox send two requests of its own for the model of a language: a HEAD to the catalogue of the models (`browser.ml.modelHubRootUrl`, by default https://model-hub.mozilla.org/) and, after the consent, the download. Neither carries the context that asked, so both take the road of the session, which is not the road of a context with a proxy of its own.

A context has a road of its own when the roads pref carries an entry for it (`StealthContextHasItsOwnRoad`, netwerk/base/StealthRoute): the Juggler writes one only for a context with a proxy of its own, and a value that cannot be read counts as one for every context. A context whose proxy equals the session's counts too: a page reads the same answer, from the declaration and after the declared time.

- `available()`: the parent answers the content process as the catalogue does for a model it has, without the HEAD, after the declared time (the page reads "downloadable"). The request carries no context, so one context with a road of its own is enough (`StealthSomeContextHasItsOwnRoad`).
- `install()` and `start()`: Mozilla's consent is shown unchanged. "Cancel", a navigation and a closed window answer as Mozilla's code does. "Allow" in a context with a road of its own is not passed on: no model is downloaded for it, and the promise of the page stays pending, as for a consent nobody answers.

With no such context (no proxy, or the one of the session only) Mozilla's code runs unchanged: the HEAD goes out as in retail.

The declared time is `available_first_ms` for a call that sets up the connection to the catalogue and, on an open one, a time of `available_ms` drawn at random (`gfx/thebes/StealthDeclaredTimes.h`, shared with fingerprint/js-surface/webauthn-capabilities). The connection is closed after `network.http.http2.timeout` without a call, Firefox's own idle time, and the next call pays the first time again. The core draws both from the times of that HEAD measured on a home line, so the declared time is the one of a home line. Behind a slow proxy a page still reads a plausible time: no site knows the distance to Mozilla's catalogue. With no declared time the answer is not delayed.

## Limits

- While a context with a road of its own exists, the contexts on the session's road read the declared answer too and their HEAD is not sent. A context that had one keeps its entry in the roads pref after it closes (its requests still in flight need it), so this lasts for the life of the browser. The e2e reads both kinds of context in the same browser.
- The declared answer says the catalogue has the model even when the catalogue could not be asked or would say otherwise. The e2e reads it with the catalogue's port closed.

## What stays as in Firefox

- A language the resolver does not know reads "unavailable" from Mozilla's code, before our hook.
- A model a person has installed is revalidated by Firefox with a HEAD for its ETag (`toolkit/components/ml/content/ModelHub.sys.mjs:2696`, `if (revision === "main" && !chromeFile)`), on the road of the session, as Firefox's other requests. A context with a road of its own never installs a model, so a page of such a context cannot make one be there.

## Hooks in Mozilla files

`toolkit/components/ml/ipc/HWInferenceParent.cpp`, function `RecvIsModelAvailable`: after the resolver knows the id and after Mozilla's testing answer, `StealthAnswerAvailableBehindARoad` takes the answer over when a context has a road of its own. The include of our header.

`dom/media/webspeech/recognition/SpeechModelDownloadPermissionRequest.cpp`, function `ShowSpeechModelDownloadConsent`: its first line wraps the answer of the consent in `StealthNoDownloadBehindARoad`. The include of our header.

## Our own files

`dom/media/webspeech/recognition/StealthSpeechRoad.h`: the declared answer of `available()` and the consent of a context with a road of its own. The predicates on the roads are in netwerk/base/StealthRoute (network/route), and the clock of the declared times in `gfx/thebes/StealthDeclaredTimes.h`.

The preferences are declared in platform/prefs.

## Shape

chosen: hooks=4 files=2 removed=0 conflicts=0; one hook at the start of SpeechModelResolver's authorization of a download instead of the consent: hooks=4 files=2 removed=0 conflicts=0; passing the context down to ModelHub so that its two requests leave on the context's road: hooks=14 files=7 removed=6 conflicts=0; why the first would also leave pending the install() of a model a person has already installed, which needs no request, and the second rewrites the messages of PHWInference and the channels ModelHub makes, which the next version moves.

The second other shape would change PHWInference.ipdl, HWInferenceChild, HWInferenceParent, nsIMLModelHub.idl, ModelHub.sys.mjs, and the two callers in dom/media/webspeech: more files of Mozilla and lines removed at every port.
