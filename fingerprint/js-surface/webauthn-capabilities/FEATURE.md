# fingerprint/js-surface/webauthn-capabilities

Category: spoof
Prefs: zoom.stealth.fpp.hw_seed (the engine is on), zoom.stealth.webauthn.platform_authenticator, zoom.stealth.webauthn.uvpaa_first_ms, zoom.stealth.webauthn.uvpaa_ms
Test: the wrapper's e2e tests/test_webauthn_capabilities_are_the_windows_ones_e2e.py (`PublicKeyCredential.getClientCapabilities()` against the record of retail Firefox for Windows, the declared answer and times of `isUserVerifyingPlatformAuthenticatorAvailable()`, and a `create()`/`get()` that waits), and the gtests StealthWebAuthnCapabilities.*, StealthDeclaredTimes.* and StealthWaitingWebAuthnService.*; for the hook on `AuthrsService`, rule 11 of build/stealth_check_sources.py

## What it does

`PublicKeyCredential.getClientCapabilities()` answers 17 keys, and four of them
(`extension:largeBlob`, `hybridTransport`, `passkeyPlatformAuthenticator`,
`userVerifyingPlatformAuthenticator`) are constants of the build: true on Windows,
false on Linux. They say what the build can use, not what the machine has: retail
Firefox 159 for Windows answers true on a runner with no platform authenticator. A
declared machine on a Linux build answers as the Windows build. Without a seed the
build answers as Firefox.

`PublicKeyCredential.isUserVerifyingPlatformAuthenticatorAvailable()` says whether
Windows Hello is set up on the machine. A declared machine answers what the core
declares (`platform_authenticator`, 1 or 0) on Windows and on Linux, and
`webauthn.dll` is not asked. The launch gate refuses an engine that is on with the
value undeclared.

It also takes the time a page reads on that machine: `uvpaa_first_ms` for the first
call of the browser, and for each call after it a time of the list `uvpaa_ms` (whole
milliseconds separated by commas) drawn at random. The core draws the list from the
times measured on a retail Firefox for Windows; the order of the times of a real
machine is chance, so no sequence repeats within a browser or at the next launch of
the same seed. A time is not a byte of the page, so one seed need not give the same
one twice. A call made while the first one is still out ends with it. The clock is one
for the whole browser, on the parent's main thread; the answer waits in a delayed
runnable and no thread sleeps. A machine without Windows Hello declares 0 and an empty
list, and a text that is not a list counts as empty: nothing is delayed.

A declared machine that cannot show the Windows Hello dialog (a hidden Windows
session, and Linux) holds a `create()` or `get()` pending until the page cancels it,
as retail does while the user has not answered. Cancelling takes 6 ms: a request
made before the cancel of the one before is over ends with `UnknownError` when it is
over. The end of a cancel is an event of its own on the parent's main thread, armed
before authrs hears of the cancel: a request read before it fails and one read after
it waits, however long that thread took in between. On Linux the requests a security
key can answer also go to authrs, Firefox's service for the keys. Its calls run on a
serial background queue, in the order the requests come in: authrs joins its USB
thread when it cancels, up to 100 ms, and on the main thread of the parent a page
would read that wait. Limit: on Linux, when authrs times out, a key inserted
afterwards is no longer served, while the page stays pending as in retail.

## Hooks in Mozilla files

`dom/webauthn/PublicKeyCredential.cpp`, function `GetClientCapabilities`: in the
branch of the other systems of each of the four keys, Mozilla's `false` is wrapped
in `StealthWindowsBuildCapability(false)`. The include of our header.

There are four hooks and not one before `MaybeResolve` because each sits where a value of `GetClientCapabilities` is born; a single hook at the end would correct the values downstream of their birth.

`dom/webauthn/WebAuthnService.cpp`, function `GetIsUVPAA`:
`StealthDeclaredPlatformAuthenticator` answers before the platform service is asked.
The include of our header.

`dom/webauthn/WebAuthnService.h`, the end of the constructor:
`StealthWebAuthnServiceAtBirth` takes the two services Firefox has just chosen and,
when the declared machine cannot show the dialog, puts the waiting service in both.
Every call of a transaction, its cancellation included, then reaches the same object
through Mozilla's own `DefaultService` and `AuthrsService`, and so does the `Cancel`
that `WebAuthnService` sends to authrs after every answer: called straight, it would
wait on the main thread for the join the queue is running. A page that asks
`isUserVerifyingPlatformAuthenticatorAvailable()` first makes the service in a
background task, so the function does not check the thread (the header says why).
No test goes red if a later version of Firefox sets a service after the hook: the
wait shows only when an answer reaches the main thread while the queue is inside the
join, and no runner can force that. Rule 11 of `build/stealth_check_sources.py` reads
the constructor instead. The include of our header.

`dom/webauthn/WebAuthnTransactionParent.cpp`, function `RecvRequestIsUVPAA`: the
resolver is wrapped in `StealthDeclaredUvpaaTime` when the request arrives, so that
what the host takes to answer is inside the declared time. The include of our header.

`dom/webauthn/moz.build`: the waiting service is compiled.
`dom/webauthn/tests/gtest/moz.build`: the two gtest sources and the include path they
need.

## Our own files

`dom/webauthn/StealthWebAuthnCapabilities.h`: the answer of the build at hand or true
when the engine is on, the declared authenticator, and its declared times.
`gfx/thebes/StealthDeclaredTimes.h`: the clock of the declared times of a call (the first
one, then one of a list, and the first again after an idle time when the caller has one),
shared with network/speech-recognition; this folder has none, the first call of the browser is the only first.
`dom/webauthn/StealthWaitingWebAuthnService.{h,cpp}`: the service that holds a
request.

The preferences are declared in `platform/prefs`, and the launch gate that checks
`platform_authenticator` is `platform/declaration-gate`'s.

## Shape

chosen: hooks=15 files=6 removed=4 conflicts=0; one hook that rewrites the answer of getClientCapabilities before the promise resolves: hooks=13 files=6 removed=2 conflicts=0; hooks on create(), get() and cancel in WebAuthnTransactionParent instead of the choice of the service: hooks=18 files=6 removed=5 conflicts=0; two hooks that wrap the getters DefaultService() and AuthrsService() instead of the choice at birth: hooks=16 files=6 removed=6 conflicts=0; why the first corrects values after they are born, the second puts one choice in three places that a new request type of the next version has to join, and the last rewrites two lines of Mozilla in a header that the choice at birth leaves as they are.

The first other shape would add one call before `promise->MaybeResolve(capabilities)` in PublicKeyCredential::GetClientCapabilities (dom/webauthn/PublicKeyCredential.cpp) and rewrite four entries, found again by their names.
The platform branches of that function would still append their own `false` entries first.
