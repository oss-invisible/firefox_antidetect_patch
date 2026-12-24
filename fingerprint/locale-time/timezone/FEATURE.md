# fingerprint/locale-time/timezone

Category: spoof
Prefs: juggler.locale.override, juggler.timezone.override
Test: gtests `StealthTimezone.*` (dom/base/test/gtest/TestStealthTimezone.cpp), wrapper:tests/test_context_locale_e2e.py,
wrapper:tests/test_a_launch_and_a_context_timezone_reach_the_page_e2e.py, wrapper:tests/test_text_with_no_lang_takes_the_language_of_its_context_e2e.py,
wrapper:tests/test_bypass_csp_e2e.py

## What it does

Every realm, every worker, `document.lastModified`, EXSLT's `date:date-time()` and the text of a document that declares no language read the
time zone and the language the session or the context declares, never the host's. The declaration is read by
`dom/base/StealthSessionDeclaration.{h,cpp}` (folder `fingerprint/locale-time/session-declaration`); this folder carries the hooks that call
it. The zone and the language of a top context are seeded in the parent from the session when the context attaches and replaced per context
when a client sets its own; `BrowsingContext::DidSet` carries a change to the realms already alive, and every realm takes its zone at birth
from its context. With nothing declared every caller keeps Firefox's own path.

## Hooks in Mozilla files

Each with what goes red without it.

- `docshell/base/BrowsingContext.cpp`: at the end of `Attach` `SeedDeclaredTimezoneAndLanguage(this);`; in `DidSet(LanguageOverride)` and
  `DidSet(TimezoneOverride)` the getter wrapped in `StealthLanguageOrSession` / `StealthTimezoneOrSession`, and
  `StealthSetRealmLocaleOverride` in place of `JS::SetRealmLocaleOverride` (it also refreshes the language of the window's document). The two
  e2e of locale and timezone.
- `js/xpconnect/src/nsXPConnect.cpp`: the last line of `xpc::InitGlobalObjectOptions` is `SetDeclaredRealmTimeAndLanguage(...)`, after
  Mozilla's own values; nothing with `aForceUTC` or `aLocaleEnUS`. The same e2e.
- `dom/base/Document.cpp`, time: at both callers of `GetFormattedTimeString` a `StealthTimeDocumentScope` names the document, and the
  function's `PR_ExplodeTime` is `StealthExplodeTime`. The timezone e2e (`document.lastModified`) and `StealthTimezone.*`.
- `dom/base/Document.cpp`, language: `RecomputeLanguageFromCharset` wraps Mozilla's lookup in `StealthDocumentCharsetLanguage`, and
  `SetContainer` calls `StealthDocumentContainerSet` once the context exists. The e2e of text with no `lang` (a loaded page and an
  `about:blank` frame). `Document.h` declares the friend that opens the private recompute.
- `dom/base/Document.cpp`, `InitCSP`: the early return when `CSP_IsBypassedFor` (folder `automation/bypass-csp`). The bypass CSP e2e.
- `dom/xslt/xslt/txEXSLTFunctions.cpp`: in `date:date-time()` a `StealthTimeDocumentScope` of the source document Mozilla just found, and
  `StealthExplodeTime` in place of `PR_ExplodeTime`; Mozilla's choice between UTC and local time stays. The timezone e2e.
- `dom/base/test/gtest/moz.build`: our gtest.

## Our own files

- `dom/base/test/gtest/TestStealthTimezone.cpp`

No copy of Mozilla code.
