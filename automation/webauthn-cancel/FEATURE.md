# automation/webauthn-cancel

Category: juggler
Prefs: none read directly
Test: the wrapper's e2e tests/test_a_webauthn_request_the_client_cancels_is_rejected_as_by_cancel_e2e.py (test_a_request_the_client_cancels_is_rejected_as_by_the_prompts_cancel, for create() and get(): the DOMException name and message the page reads after Page.cancelWebAuthnRequest equal the ones it reads after the Cancel button of Firefox's prompt, or, where the system shows its own dialog, after the call that button makes; test_with_no_request_the_cancel_does_nothing_and_reaches_only_its_tab, the negative control); node juggler/tests/cancel_webauthn_hands_the_prompts_transaction_to_the_service.test.mjs (the tid the service runs as its modal operation goes to nsIWebAuthnService.cancel once, nothing is called when there is none, a build without the component fails loudly)

## What it does

A page that calls `navigator.credentials.create()` or `get()` with no security key at hand waits until the request times out,
which can be minutes, unless the person presses Cancel on the security-key prompt. An automation client has no hand on that
prompt, and on Windows the prompt is the system's own dialog. Two commands of the Page domain give it the person's Cancel:

- `Page.webAuthnRequestPending` `{}` -> `{pending: boolean}`: whether a page of this tab (the top document or any frame) has a
  WebAuthn request that the WebAuthn service runs as its modal operation, the one the prompt is shown for.
- `Page.cancelWebAuthnRequest` `{}` -> `{cancelled: boolean}`: cancels that request with `nsIWebAuthnService.cancel(tid)`, the
  call the prompt's Cancel button makes (`toolkit/modules/WebAuthnPromptHelper.sys.mjs`, `buildCancelAction`), with the tid of
  that request. The page's promise is rejected with what the service gives for a person's Cancel; `false`, and nothing done,
  when the tab has no such request.

The tid is read from the WebAuthn service and its actors, not from the prompt, so the commands work on every system, whichever
prompt the system shows: on Windows and on macOS the platform's dialog replaces Firefox's and no `webauthn-prompt` names the
request. A conditional request (autofill) has no prompt and no Cancel button, and a request whose related origins are still being
checked has not reached the service: neither counts as pending, and neither is cancelled. Nothing of `navigator.credentials`, of
the page or of any pref changes; a session that never sends the commands never loads the module.

## Hooks in Mozilla files

- `dom/webauthn/WebAuthnService.h` (member, class WebAuthnService, after `NS_DECL_NSIWEBAUTHNSERVICE`): `friend class
  StealthWebAuthnPending;`. It reads `mActiveTransaction`, the service's modal operation, and changes nothing.
- `dom/webauthn/WebAuthnTransactionParent.h` (member, class WebAuthnTransactionParent, after `friend class
  RelatedOriginCheckHandler;`): `friend class StealthWebAuthnPending;`. It reads `mTransactionId` and `mWebAuthnService` of the
  tab's actors, and changes nothing.
- `juggler/moz.build` (folder automation/juggler): `DIRS += ["webauthncancel"]` and `"StealthCancelWebAuthn.js"` in the modules
  packaged under `modules/juggler`; `juggler/protocol/Protocol.js` and `juggler/protocol/PageHandler.js` (same folder): the two
  methods.

## Shape

chosen: hooks=2 files=2 removed=0 conflicts=0; Juggler takes the tid from the `webauthn-prompt` notifications: hooks=0 files=0 removed=0 conflicts=0; why the notifications are sent only where Firefox shows its own prompt, and on Windows and macOS the system's dialog replaces it, so the command would answer "nothing pending" there for a request that waits.

A third shape was counted and rejected: a notice in `WebAuthnService::MakeCredential` and `GetAssertion` keeping a map of tab to
tid (hooks=5 files=3 removed=0 conflicts=0), which needs a release when the transaction ends and holds a second copy of what the
service already holds. The two friend lines read the service's own state at the moment of the command, and depend only on the
names of three members; a port that renames one fails to build, loudly.

## Our own files

- `juggler/webauthncancel/` (`nsIJugglerWebAuthnPending.idl`, `StealthWebAuthnPending.h`, `StealthWebAuthnPending.cpp`,
  `components.conf`, `moz.build`): the component `@mozilla.org/juggler/webauthn-pending;1`, parent process only.
  `pendingTransactionId(browsingContextId)` walks every browsing context of the tab, takes the WebAuthn actors of each current
  window global, and gives the tid an actor holds when the service runs that same tid as its modal operation; 0 otherwise.
- `juggler/StealthCancelWebAuthn.js`: `stealthWebAuthnPending(browsingContext)` and `stealthCancelWebAuthn(browsingContext)`,
  imported by the two methods of `PageHandler.js` when they are called. It throws when the component is not registered, rather
  than answer that nothing is pending.
- `juggler/tests/cancel_webauthn_hands_the_prompts_transaction_to_the_service.test.mjs`: the real `PageHandler.js`,
  `Protocol.js`, `PrimitiveTypes.js` and `StealthCancelWebAuthn.js` on a fake engine, through the protocol's scheme, with the
  negative controls.
