# fingerprint/locale-time/accept-language

Category: other, spoof
Prefs: intl.accept_languages
Test: wrapper:tests/test_accept_language_on_the_wire_e2e.py::test_every_request_of_a_session_carries_the_retail_accept_language (raw Accept-Language header on a local socket, every request kind; also wrapper:tests/test_context_locale_e2e.py for the context locale)

## What it does

The `Accept-Language` a request carries when its BrowsingContext has a `languageOverride`. The override is a language LIST, not one tag: `juggler.locale.override` seeds the field with the same list the core writes to `intl.accept_languages` ("it-IT, it, en-US, en"), because `navigator.languages` is split from it. Copied as it is, the list would go out raw (spaces, no q-values) on every request that has a BrowsingContext, while requests without one (service workers, shared workers) take Mozilla's `intl.accept_languages` path, which sends the prepared form: two different headers in one session, and only the second is what Firefox sends. The override is prepared by the same Rust helper that prepares `intl.accept_languages`, so a list sends exactly what Firefox sends for it; a single tag ("de-DE") prepares to itself. An override that prepares to an empty string sets no header (`nsHttpHeaderArray::SetHeader` discards an empty value).

## A request with no BrowsingContext

The request of a service worker or of a shared worker, the script of a service worker and the request a closing page leaves behind have no BrowsingContext to ask for a language. Their header carries the language of their context, the userContextId of the request, as `stealthfox.language.containers` declares it, whether or not a page of that context is alive. A context with no entry, and a request of the system, of an expanded principal or with no principal, keep Mozilla's `intl.accept_languages` value; a null principal is read as a web one.

## Hooks in Mozilla files

In `netwerk/protocol/http/nsHttpHandler.cpp` and `netwerk/protocol/http/HttpBaseChannel.cpp`; own code in `netwerk/protocol/http/StealthAcceptLanguage.h` (header only, `mozilla::net::StealthPrepareAcceptLanguages(const char*)`, returns an `nsAutoCString`; it is the three lines of Mozilla's file-static `PrepareAcceptLanguages`: a null check, a string, the call to `rust_prepare_accept_languages` of `mozilla/net/rust_helper.h`; the e2e catches a drift).

- registration: `#include "StealthAcceptLanguage.h"` in our block after Mozilla's includes.
- wrap-expression, `nsHttpHandler::AddStandardRequestHeaders`: `acceptLanguage.Assign(StealthPrepareAcceptLanguages(aLanguageOverride.get()));` in Mozilla's `if (!aLanguageOverride.IsEmpty())` branch. Mozilla's `SetHeader(nsHttp::Accept_Language, ...)` and `if (NS_FAILED(rv)) return rv;` are as in the tag, so the header keeps its position on the wire (after Accept, before Prefer). Mozilla's static `PrepareAcceptLanguages` is not declared in front of the function.
- registration, `HttpBaseChannel.cpp`: `#include "StealthAcceptLanguage.h"`.
- wrap-expression, `HttpBaseChannel::Init`: `StealthLanguageOfALoadWithNoContext(mLoadInfo, EmptyCString())` in the branch with no BrowsingContext. Gtest: `StealthAcceptLanguageOfALoadWithNoContext`.

There is no mochitest, because no round runs mochitests; the wrapper e2e proves the same on the wire.
