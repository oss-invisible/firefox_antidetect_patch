/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

"use strict";

// STEALTHFOX [B217]: the id jugglerSendMouseEvent returns travels on the event
// it hands to Mozilla's nsContentUtils::SynthesizeMouseEvent, and the process
// that handles the event acks it with "juggler-mouse-event-hit-renderer". The
// client waits for that ack: with no id on the event a click never returns. The
// id is put on the event inside SynthesizeMouseEvent, so the event goes through
// that function. In this process the dispatch is in place, so the ack is there
// when the call returns: no wait.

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

add_task(async function test_the_press_of_the_door_is_acked_with_its_id() {
  const { browser, win } = openPage();
  const acks = [];
  const observer = (subject, topic, info) => acks.push(info);
  Services.obs.addObserver(observer, "juggler-mouse-event-hit-renderer");
  let pressed = 0;
  win.addEventListener("mousedown", () => pressed++, true);

  const id = win.windowUtils.jugglerSendMouseEvent(
    "mousedown",
    null,
    10,
    10,
    0,
    1,
    0,
    1,
    0
  );
  Services.obs.removeObserver(observer, "juggler-mouse-event-hit-renderer");

  Assert.equal(pressed, 1, "the page got the mousedown");
  Assert.greater(id, 0, "the door numbered the event");
  Assert.deepEqual(
    acks,
    [`mousedown ${id} chrome`],
    "the handled press is acked with the id the door returned"
  );
  browser.close();
});
