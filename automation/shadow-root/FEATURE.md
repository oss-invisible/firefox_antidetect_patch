# automation/shadow-root

Category: juggler
Prefs: none read directly (the engine gate `StealthEngineActive()` reads `zoom.stealth.fpp.hw_seed`)
Test: wrapper `tests/test_ua_widget_not_selectable.py::test_an_author_closed_shadow_root_is_still_reachable`, `tests/test_ua_widget_not_selectable.py::test_the_page_itself_still_sees_null_on_both_kinds_of_closed_root` (the same closed root is null for the page and found by the sandbox), `tests/test_shadow_trusted_input.py`

## What it does

The `shadowRoot` getter of an element hides closed roots from the page (spec answer: null). The automation sandbox (Juggler's isolated world, a `Cu.Sandbox` on an `ExpandedPrincipal`) is given the author's closed root so selectors can pierce it; it never gets a UA widget (the calendar button of `<input type=date>`, video controls, ...), which would add engine internals to the page's DOM as seen by automation. The page keeps reading null on both kinds of closed root; with the engine off the getter is upstream's.

The decision is `StealthClosedShadowRootForBindings(aElement, aSubject, aMozilla)` in `dom/base/StealthShadowRoot.h` (inline, on purpose, namespace `mozilla::dom`). It takes the element, reads its shadow root itself with `GetShadowRoot()` (the same inline getter Mozilla's getter calls), asks `StealthClosedShadowRootException(aElement, aSubject)` and returns the root it gives for the automation sandbox, else `aMozilla`, which is Mozilla's own `nullptr`. The order of the tests in the exception is deliberate: the principal test (one load and one compare off `BasePrincipal::mKind`) goes first, so content returns on it and never reaches the UA-widget test or the pref read. What content pays there is readable from JS as a timing ratio (a closed root against an element with no root), so the content path stays one load and one compare.

The getter needs the caller's principal, so the attribute is declared `[NeedsSubjectPrincipal, BinaryName="shadowRootForBindings"]`: same attribute, same name, same spec answer for the page, nothing new on `Element.prototype` (a new accessor would be the tell).

## Hooks in Mozilla files

Declared exceptions (the member + new BinaryName form would add one call and one `GetShadowRoot()` on every path of `el.shadowRoot`, moving a ratio a page measures; the lines stay as they are):

- `dom/base/Element.cpp`, `Element::GetShadowRootForBindings`: the signature takes `nsIPrincipal& aSubject` (one line rewritten).
- `dom/base/Element.h`: the declaration with the same parameter (one line rewritten).
- `dom/webidl/Element.webidl`: `[NeedsSubjectPrincipal, BinaryName="shadowRootForBindings"]` on the `shadowRoot` attribute (one line rewritten).

A wrap of Mozilla's expression (not an exception): in `Element::GetShadowRootForBindings`, the `return nullptr;` of the closed-or-no-root branch is `return StealthClosedShadowRootForBindings(this, aSubject, nullptr);`. No local of the getter is passed: `this` and `aSubject` are the object and the parameter above, and Mozilla's `nullptr` is the third argument, the answer for everyone but the sandbox.

Registration: `#include "StealthShadowRoot.h"` in a block of ours after Mozilla's includes in `Element.cpp`.

Port note: if Mozilla changes the getter's body or the attribute annotation the conflict is the signal; what the hook needs is the branch "shadow is null or closed" of the getter and the caller's subject principal.

## Shape

chosen: hooks=5 files=3 removed=4 conflicts=0; the caller principal read by our header, in the closed branch only: hooks=2 files=1 removed=0 conflicts=0; why the other shape costs less at a port and is not taken: the time a page can measure moves, closed root against no root reads 1.55 with it and 1.16 to 1.21 with the chosen shape, against 1.06 to 1.08 on Firefox 159.

The other shape keeps `Element.h` and `Element.webidl` as Mozilla has them and reads the caller principal in our header. It was built and measured on Linux and Windows, 12 jobs each, the three builds in the same job in alternated order (study repo `oss-invisible/ShadowRootTiming`, run 51635753621). Median of a closed root over an element with no root, with the range over the jobs:

| system | Firefox 159 | chosen shape | other shape |
|---|---|---|---|
| Linux | 1.08 (1.05-1.10) | 1.21 (1.10-1.32) | 1.56 (1.40-1.73) |
| Windows | 1.06 (1.05-1.13) | 1.16 (1.06-1.19) | 1.55 (1.35-1.67) |

One timing a page reads is worth more than three hooks: a port that changes the signature or the annotation of the getter shows it as a conflict and is redone.
