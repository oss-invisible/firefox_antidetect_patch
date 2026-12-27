/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/**
 * A request the browser makes for a page carries the page's origin attributes:
 * here, the XMLHttpRequest of WebAuthnRelatedOriginFetcher. The page is known
 * where the check starts (RelatedOriginFetcher._run) and is kept with the abort
 * signal of that check, which reaches the function that makes the request.
 * setOriginAttributes also gives the request the language, the user agent and
 * the offline state of that context
 * (netwerk/protocol/http/StealthContextRequest.h).
 */

const gPages = new WeakMap();

/** Called by _run once the check has its abort controller. */
export function stealthKeepPageContext(aSignal, aManager) {
  gPages.set(aSignal, aManager.documentPrincipal.originAttributes);
}

/** Called between open() and send(). */
export function stealthApplyPageContext(aRequest, aSignal) {
  aRequest.setOriginAttributes(gPages.get(aSignal));
}
