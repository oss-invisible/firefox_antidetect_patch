/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

"use strict";

// STEALTHFOX [B299]: a mouse event of the Juggler door is born the declared
// latency before its dispatch. The door only declares the latency; the stamp is
// written inside Mozilla's nsContentUtils::SynthesizeMouseEvent, so the event
// goes through that function. The latency is the stimulus and not a wait: the
// birth is `dispatch - latency`, and the dispatch is before the reading of
// `after`, whatever the speed of the machine.

const LATENCY_MS = 10000;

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

add_task(async function test_a_press_of_the_door_is_born_its_latency_ago() {
  const { browser, win } = openPage();
  const stamps = [];
  win.addEventListener("mousedown", event => stamps.push(event.timeStamp), true);

  win.windowUtils.jugglerSendMouseEvent(
    "mousedown",
    null,
    10,
    10,
    0,
    1,
    0,
    1,
    LATENCY_MS
  );
  const after = win.performance.now();

  Assert.equal(stamps.length, 1, "the page got the mousedown");
  Assert.less(
    stamps[0],
    after - LATENCY_MS / 2,
    "the mousedown is born the declared latency before its dispatch"
  );
  browser.close();
});
