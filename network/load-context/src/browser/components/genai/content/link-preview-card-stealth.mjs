/**
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

/**
 * A request the browser makes for a page carries the page's origin attributes:
 * here, the image of a link preview card. The attributes are read when the
 * preview starts to fetch the page, and the moz-remote-image URL of the image
 * names a null principal that has them.
 */

// One principal for each origin attributes, so the same image of the same
// context keeps one URL.
const gPrincipals = new Map();

/**
 * The data of a page, with the origin attributes of the browser it is read for:
 * the one selected when the fetch starts, as for the fetch itself.
 */
export function StealthPageDataInContext(aWindow, aPageData) {
  const attributes =
    aWindow.gBrowser.selectedBrowser.browsingContext.originAttributes;
  return aPageData.then(data => {
    data.stealthOriginAttributes = attributes;
    return data;
  });
}

/**
 * The URL of the image of a card. Data with no page gives no image.
 */
export function StealthImageOfPage(aPageData, aURL) {
  const attributes = aPageData.stealthOriginAttributes;
  if (!attributes) {
    return "";
  }
  const suffix = ChromeUtils.originAttributesToSuffix(attributes);
  let principal = gPrincipals.get(suffix);
  if (principal === undefined) {
    principal = Services.scriptSecurityManager.principalToJSON(
      Services.scriptSecurityManager.createNullPrincipal(attributes)
    );
    gPrincipals.set(suffix, principal);
  }
  return aURL + "&" + new URLSearchParams({ principal });
}
