# fingerprint/locale-time/accept-language

Category: other, spoof
Prefs: intl.accept_languages
Test: wrapper:tests/test_accept_language_on_the_wire_e2e.py::test_every_request_of_a_session_carries_the_retail_accept_language (the raw
header on a local socket, every request kind), wrapper:tests/test_context_locale_e2e.py (the locale of a context), gtests
`StealthAcceptLanguageOfALoadWithNoContext.*`

## What it does

The `Accept-Language` of a request whose BrowsingContext has a `languageOverride`, and of a request that has no BrowsingContext.

The override is a language LIST, not one tag (`navigator.languages` is split from it). Sent as it is it would go out raw, with spaces and no
q-values, while requests without a BrowsingContext send the prepared form: two headers in one session, and only the second is what Firefox
sends. The override goes through Mozilla's `PrepareAcceptLanguages`, the function `intl.accept_languages` goes through, so a list sends what
Firefox sends for it. An override that prepares to nothing sets no header.

The request of a service worker or of a shared worker, the script of a service worker and the request a closing page leaves behind have no
BrowsingContext. Their header carries the language of the userContextId of the request, as `stealthfox.language.containers` declares it,
whether or not a page of that context is alive. A context with no entry, and a request of the system, of an expanded principal or with no
principal, keep Mozilla's value; a null principal is read as a web one.

## Hooks in Mozilla files

- `netwerk/protocol/http/nsHttpHandler.cpp`: an include, and in `AddStandardRequestHeaders` the expression
  `StealthPrepareAcceptLanguages(aLanguageOverride.get())` in Mozilla's override branch, so the header keeps its place on the wire. The wire
  e2e goes red without it.
- `netwerk/protocol/http/HttpBaseChannel.cpp`: an include, and in `Init` `StealthLanguageOfALoadWithNoContext(mLoadInfo, EmptyCString())` in
  the branch with no BrowsingContext. The gtests and the wire e2e go red without it.
- `netwerk/test/gtest/stealth.build`: the gtest.

## Our own files

- `netwerk/protocol/http/StealthAcceptLanguage.h` (the preparation; it declares Mozilla's static function for its one includer,
  `nsHttpHandler.cpp`, and a change of that function's signature stops the build)
- `netwerk/protocol/http/StealthLoadLanguage.h` (the request with no BrowsingContext)
- `netwerk/test/gtest/TestStealthAcceptLanguageOfALoadWithNoContext.cpp`

No copy of Mozilla code.
