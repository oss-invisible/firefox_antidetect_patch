# automation/shadow-root

Category: juggler
Prefs: none read directly (the engine gate `StealthEngineActive()` reads `zoom.stealth.fpp.hw_seed`)
Test: wrapper `tests/test_ua_widget_not_selectable.py::test_an_author_closed_shadow_root_is_still_reachable`, `tests/test_ua_widget_not_selectable.py::test_the_page_itself_still_sees_null_on_both_kinds_of_closed_root` (the same closed root is null for the page and found by the sandbox), `tests/test_shadow_trusted_input.py`

## What it does

The `shadowRoot` getter of an element hides closed roots from the page (spec answer: null). The automation sandbox (Juggler's isolated world, a `Cu.Sandbox` on an `ExpandedPrincipal`) is given the author's closed root so selectors can pierce it; it never gets a UA widget (the calendar button of `<input type=date>`, video controls, ...), which would add engine internals to the page's DOM as seen by automation. The page keeps reading null on both kinds of closed root; with the engine off the getter is upstream's.

The decision is `StealthClosedShadowRootForBindings(aElement, aMozilla)` in `dom/base/StealthShadowRoot.h` (inline, namespace `mozilla::dom`). It reads the shadow root with `GetShadowRoot()` (the inline getter Mozilla's getter calls) and returns it to the automation sandbox, else `aMozilla`, which is Mozilla's `nullptr`. The caller is `nsContentUtils::SubjectPrincipal()`, read only when there is a root: the binding calls the getter in the caller's realm, so the sandbox arrives as itself through its Xray. The principal test (one load and one compare off `BasePrincipal::mKind`) goes before the UA-widget test and the pref read, so content returns on it; what content pays on a closed root against an element with no root is readable from JS as a timing ratio.

## Hooks in Mozilla files

A wrap of Mozilla's expression: in `Element::GetShadowRootForBindings`, the `return nullptr;` of the closed-or-no-root branch is `return StealthClosedShadowRootForBindings(this, nullptr);`. `Element.h` and `Element.webidl` are Mozilla's.

Registration: `#include "StealthShadowRoot.h"` in a block of ours after Mozilla's includes in `Element.cpp`.

Port note: if Mozilla changes the getter's body the conflict is the signal; what the hook needs is the branch "shadow is null or closed" of the getter.

## Shape

chosen: hooks=2 files=1 removed=1 conflicts=0; a parameter on the getter, filled by the binding through NeedsSubjectPrincipal: hooks=5 files=3 removed=4 conflicts=0; why the chosen one: a port keeps Mozilla's signature and annotation, and the time a page reads between a closed root and an element with no root is measured on the build of this shape against stock Firefox.
