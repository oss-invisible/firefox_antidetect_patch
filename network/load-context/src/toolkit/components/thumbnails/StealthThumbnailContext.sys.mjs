/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The background picture of a page the user visited (BackgroundPageThumbs) loads that page again, on its own, with no
// page of the client behind it. That load belongs to the context the visit was made in: it leaves by that context's proxy
// and roads and says what that context declares (language, user agent, timezone and the rest), as every request of a page
// of the context does. It keeps an identity of its own inside the context, emptied after each picture, so it carries no
// cookie of the user. The client sees none of it: no target, no event, no route, no script of its own.
//
// A picture that cannot be dressed like that is not taken: the history names no context for the address, or the context
// is gone, closed or offline, or the client watches or rewrites its requests (routes, extra headers, HTTP credentials).
//
// In a browser Juggler does not drive there is no registry, and Mozilla's capture runs unchanged.

const lazy = {};

ChromeUtils.defineESModuleGetters(lazy, {
  PlacesUtils: "resource://gre/modules/PlacesUtils.sys.mjs",
  TargetRegistry: "resource://gre/modules/juggler/TargetRegistry.js",
});

// The origin attribute that keeps the cookies and the cache of the pictures apart from those of their context.
const IDENTITY_TAG = "thumbnail";

// What is known of a capture: ASKING while the history is read, then the userContextId of the last visit of its address.
const ASKING = Symbol("asking");
const gContexts = new WeakMap();

async function contextOfLastVisit(url) {
  const db = await lazy.PlacesUtils.promiseDBConnection();
  const rows = await db.executeCached(
    `SELECT v.userContextId AS userContextId
       FROM moz_places h
       JOIN moz_historyvisits v ON v.place_id = h.id
      WHERE h.url_hash = hash(:url) AND h.url = :url
      ORDER BY v.visit_date DESC
      LIMIT 1`,
    { url }
  );
  return rows.length ? rows[0].getResultByName("userContextId") : null;
}

/**
 * The guard at the entry of the capture queue. True while the next capture may not start: its context is still being read
 * from the history, or no picture of it can be taken (the capture is then closed as a load that failed). Before a capture
 * starts, a browser of its own is asked for, since the context of a browser is fixed when it is born.
 */
export function stealthHoldsThumbnail(thumbs, reasonNoLoad) {
  const registry = lazy.TargetRegistry.instance();
  const capture = thumbs._captureQueue?.[0];
  if (!registry || !capture || capture.pending || capture.startDate) {
    return false;
  }
  const userContextId = gContexts.get(capture);
  if (userContextId === ASKING) {
    return true;
  }
  if (userContextId === undefined) {
    gContexts.set(capture, ASKING);
    contextOfLastVisit(capture.url)
      .catch(error => {
        console.error(error);
        return null;
      })
      .then(found => {
        if (thumbs._captureQueue?.[0] !== capture) {
          return;
        }
        if (found === null) {
          capture._done(null, null, reasonNoLoad);
          return;
        }
        gContexts.set(capture, found);
        thumbs._processCaptureQueue();
      });
    return true;
  }
  if (!registry.browserContextForUserContextId(userContextId)?.canLoadOutsidePages()) {
    capture._done(null, null, reasonNoLoad);
    return true;
  }
  thumbs.renewThumbnailBrowser();
  return false;
}

/** The browser of a capture, born in the context of its visit. */
export function stealthThumbnailElement(thumbs, browser) {
  const userContextId = gContexts.get(thumbs._captureQueue?.[0]);
  if (typeof userContextId === "number") {
    browser.setAttribute("usercontextid", userContextId);
    browser.setAttribute("geckoViewSessionContextId", IDENTITY_TAG);
  }
  return browser;
}

/**
 * Dresses the browser with what its context declares, before the load is asked for, and takes it down when the capture is
 * over, with everything the load stored.
 */
export function stealthThumbnailBrowser(thumbs, reasonNoLoad, browser) {
  const capture = thumbs._captureQueue[0];
  const userContextId = gContexts.get(capture);
  if (typeof userContextId !== "number" || !capture.captureCallback || !browser.browsingContext) {
    return browser;
  }

  const end = () => {
    if (thumbs._thumbBrowser === browser) {
      browser.removeProgressListener(thumbs);
      thumbs._destroyBrowser();
    }
  };
  // The context closed or went offline while the picture was being taken: the load stops here and no picture is kept.
  const stop = () => {
    if (thumbs._captureQueue?.[0] !== capture || !capture.captureCallback) {
      return;
    }
    capture.redirectTimer?.cancel();
    end();
    capture._done(null, null, reasonNoLoad);
    // A load or a drawing that was already on its way finds a capture that is over.
    capture.pageLoaded = async () => {};
    capture._done = () => {};
  };
  const forget = lazy.TargetRegistry.instance()
    .browserContextForUserContextId(userContextId)
    .dressOutsideAPage(browser.browsingContext, stop);

  capture.doneCallbacks.push(() => {
    forget();
    // On the next turn: Capture._done is still on the stack.
    Services.tm.dispatchToMainThread(() => {
      end();
      Services.clearData.deleteDataFromOriginAttributesPattern({
        geckoViewSessionContextId: IDENTITY_TAG,
      });
      if (thumbs._captureQueue) {
        thumbs._processCaptureQueue();
      }
    });
  });
  return browser;
}
