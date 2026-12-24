/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

"use strict";

// STEALTHFOX [B301]: a wheel in lines carries the ticks of a mouse wheel, one
// for each 3 lines (the notch of Windows), so a page reads wheelDeltaY -120 a
// notch. The ticks are written inside Mozilla's nsDOMWindowUtils::
// SendWheelEvent, the function this test calls; without them a page reads a
// value made from the line height.

function openPage() {
  do_get_profile();
  const system = Services.scriptSecurityManager.getSystemPrincipal();
  const browser = Services.appShell.createWindowlessBrowser(false);
  browser.docShell.createAboutBlankDocumentViewer(system, system);
  browser.docShell
    .QueryInterface(Ci.nsIBaseWindow)
    .setPositionAndSize(0, 0, 800, 600, 0);
  const win = browser.document.defaultView;
  // Flush the layout: the events are dispatched by hit test.
  win.document.documentElement.getBoundingClientRect();
  return { browser, win };
}

add_task(async function test_a_notch_in_lines_reads_one_tick() {
  const { browser, win } = openPage();
  const deltas = [];
  win.addEventListener("wheel", event => deltas.push(event.wheelDeltaY), {
    capture: true,
    passive: true,
  });

  // One notch downwards: 3 lines, one "line or page" step.
  win.windowUtils.sendWheelEvent(
    10,
    10,
    0,
    3,
    0,
    win.WheelEvent.DOM_DELTA_LINE,
    0,
    0,
    1,
    0
  );

  Assert.deepEqual(
    deltas,
    [-120],
    "one notch of 3 lines is one tick: wheelDeltaY -120"
  );
  browser.close();
});
