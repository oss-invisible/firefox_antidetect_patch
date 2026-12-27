/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/**
 * The WebAuthn request of a tab that waits for a security key, and its cancel, for Page.webAuthnRequestPending and
 * Page.cancelWebAuthnRequest (PageHandler.js).
 *
 * A page that calls navigator.credentials.create() or get() with no key at hand waits until the request times out, which
 * can be minutes, unless the person presses Cancel on the security-key prompt. That button calls
 * nsIWebAuthnService.cancel(tid) (toolkit/modules/WebAuthnPromptHelper.sys.mjs, buildCancelAction), and the page's promise
 * is rejected with what the service gives for it. The cancel here makes that call, with that tid: the page sees the
 * rejection a person's Cancel gives, and nothing else of the page or of navigator.credentials changes.
 *
 * The tid is read from the WebAuthn service and its actors (juggler/webauthncancel, nsIJugglerWebAuthnPending), not from
 * the prompt: on Windows the system shows a dialog of its own and Firefox shows none, so no "webauthn-prompt" names the
 * request there. A conditional request (autofill) has no prompt and no Cancel button, and is never cancelled here.
 */

function pendingTransactionId(browsingContext) {
  if (!browsingContext)
    return 0;
  const factory = Cc['@mozilla.org/juggler/webauthn-pending;1'];
  // Every build of the series registers it (juggler/moz.build); without it the command would answer "nothing pending"
  // for a request that is pending.
  if (!factory)
    throw new Error('@mozilla.org/juggler/webauthn-pending;1 is not registered: juggler/webauthncancel is missing from this build');
  return factory.getService(Ci.nsIJugglerWebAuthnPending).pendingTransactionId(browsingContext.id);
}

/** True when a page of the tab of `browsingContext` has a WebAuthn request that waits for a security key. */
export function stealthWebAuthnPending(browsingContext) {
  return pendingTransactionId(browsingContext) !== 0;
}

/**
 * Cancels that request as the prompt's Cancel button does: true when there was one, false (and nothing done) when there
 * was none.
 */
export function stealthCancelWebAuthn(browsingContext) {
  const tid = pendingTransactionId(browsingContext);
  if (!tid)
    return false;
  Cc['@mozilla.org/webauthn/service;1'].getService(Ci.nsIWebAuthnService).cancel(tid);
  return true;
}
