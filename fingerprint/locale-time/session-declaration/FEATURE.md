# fingerprint/locale-time/session-declaration

Category: build
Prefs: juggler.locale.override (read by our functions, not by a hook line)
Test: gtest:Intl_Locale_StealthSystemLocales.* (intl/locale/tests/gtest/TestStealthSystemLocales.cpp; the negative controls are NothingDeclaredIsMozillasPath, WithoutADeclarationTheSystemAnswers and TheFirstOfTheDeclaredListAsOneTag: with nothing declared Mozilla's path answers) and gtest:StealthDocumentLanguage.* (dom/base/test/gtest/TestStealthDocumentLanguage.cpp) and gtest:StealthContainerLanguage.* (dom/base/test/gtest/TestStealthContainerLanguage.cpp; the negative control is AContextOfNoContainerEntryReadsTheSessionsLanguage: a context whose container has no entry reads the session's language), and wrapper:tests/test_context_locale_e2e.py::test_a_popup_read_at_once_and_its_worker_speak_the_language_of_the_context_that_opened_it for the hooks of Navigator.cpp. The suites Intl_Locale_StealthSystemLocales, StealthDocumentLanguage and StealthContainerLanguage must be in the gtest_filter of release.yml (G20, G42).

## What it does

The languages of "the machine" (`OSPreferences::GetSystemLocales`, `GetSystemLocale`) are the session's declaration (`juggler.locale.override`), not the operating system's; they are empty only when the engine starts without the core, and then Mozilla's own path answers. The declared list is the list of the machine: tags in order, without a bare language that a regional tag of the same language already stands for, without q-values, without repeats. The same declaration gives the realm's language and time zone and the document language (dom/base/StealthSessionDeclaration.*, hooked from fingerprint/screen-window/geometry's files, which carry this folder's marker).

The language of a context with no language field of its own is its opener's, then its container's, then the session's: one resolver gives the field of the top context, the field of the top of its opener, the language of its container (the static pref `stealthfox.locale.containers`, `<userContextId>=<Accept-Language list>` entries separated by `|`, written by Juggler for the live contexts; read by `intl::ContainerLanguage` and `intl::OrContainerLanguage`), then the session's declaration. `GetDeclaredLanguage`, the seed of the field and `Navigator::GetLanguages` (`StealthDeclaredLanguageOverride`) read that resolver, so the realm's `Intl`, `navigator.languages` and an `about:blank` popup read in the same turn as it opens say the same language; a worker born with no language from its owner takes its container's through `intl::OrContainerLanguage` with the userContextId of its origin attributes.

## Hooks in Mozilla files

- `dom/base/moz.build`: registration, after the closing `]` of EXPORTS.mozilla.dom (StealthSessionDeclaration.h) and after the closing `]` of UNIFIED_SOURCES (StealthSessionDeclaration.cpp). StealthDeclarationGate.h/.cpp are registered in gfx/thebes/moz.build, so nothing is missing here.
- `intl/locale/OSPreferences.cpp`: registration, `#include "mozilla/intl/StealthSessionPrefs.h"` in a block of ours after Mozilla's includes; guard, first statement of `OSPreferences::GetSystemLocales`: `if (SessionSystemLocales(aRetVal)) return NS_OK;`; guard, first statement of `OSPreferences::GetSystemLocale`: `if (SessionSystemLocale(aRetVal)) return NS_OK;`. The two functions keep their names (G41: the existing gtest calls them). SessionSystemLocales / SessionSystemLocale answer true with the declared list (or its first tag) and false when nothing is declared; on true the host's list and the cache of mSystemLocales are never read.
- `dom/base/Navigator.cpp`: registration, `#include "mozilla/dom/StealthSessionDeclaration.h"` after Mozilla's includes; wrap-expression in `Navigator::GetLanguages`: `StealthDeclaredLanguageOverride(this, bc->Top()->GetLanguageOverride())` in place of the field of the top alone. It passes the Navigator, and our function takes the browsing context from its window; the value is the field of the top when it holds one, else the resolver above.
- `dom/base/test/gtest/moz.build`: registration, `UNIFIED_SOURCES += ["TestStealthContainerLanguage.cpp"]` and `UNIFIED_SOURCES += ["TestStealthDocumentLanguage.cpp"]`.
- `intl/locale/tests/gtest/moz.build`: registration, `UNIFIED_SOURCES += ["TestStealthSystemLocales.cpp"]` after the closing `]`.

Why the guards are here and the declaration is read when the locales are asked, not where the host is read: the full explanation is in intl/locale/StealthSessionPrefs.h (user preferences, which carry juggler.locale.override, are applied after the first requests XPCOM startup can make, and OSPreferences caches what it reads for good; the one caller that can ask earlier is LocaleService::ReadRequestedLocales, whose result is the language of the browser's own interface, which a page cannot read; everything a page can reach asks later, and asks here).

## Our own files

- `dom/base/StealthSessionDeclaration.cpp`
- `dom/base/StealthSessionDeclaration.h`
- `dom/base/test/gtest/TestStealthContainerLanguage.cpp`
- `dom/base/test/gtest/TestStealthDocumentLanguage.cpp`
- `intl/locale/StealthSessionPrefs.cpp`
- `intl/locale/StealthSessionPrefs.h`
- `intl/locale/tests/gtest/TestStealthSystemLocales.cpp`
