/* Any copyright is dedicated to the Public Domain.
 * http://creativecommons.org/publicdomain/zero/1.0/ */

"use strict";

// A tab is told "stop rendering" on two channels that have no order between
// them: PBrowser and the process hang monitor. The hang monitor's copy is
// applied at the next moment the content process runs JS, which can be after a
// newer "render" request that came over PBrowser. The superseded request must
// not win.
//
// With browser.tabs.remote.force-paint false, "render" travels over PBrowser
// only and "stop rendering" over both, so the old copy is still waiting for
// content JS when the newer request is applied.

// On Linux xpcshell does not start the desktop toolkit, so no window can be
// created; headless widgets need none and have a compositor too. Read once,
// at the first use of graphics, so it is set before anything else.
if (Services.appinfo.OS == "Linux") {
  Services.env.set("MOZ_HEADLESS", "1");
}

const { TestUtils } = ChromeUtils.importESModule(
  "resource://testing-common/TestUtils.sys.mjs"
);

// Sends one message to the content process and waits for its answer. It runs JS
// there, so a pending interrupt of the hang monitor is served.
function ask(browser, name) {
  return new Promise(resolve => {
    let mm = browser.messageManager;
    let listener = () => {
      mm.removeMessageListener(name + ":done", listener);
      resolve();
    };
    mm.addMessageListener(name + ":done", listener);
    mm.sendAsyncMessage(name);
  });
}

// "test:ping" answers at once. "test:paint" changes the page and answers when
// the change has been painted, which a tab that thinks it is hidden never does.
const FRAME_SCRIPT = `
  addMessageListener("test:ping", () => sendAsyncMessage("test:ping:done"));
  addMessageListener("test:paint", () => {
    addEventListener(
      "MozAfterPaint",
      () => sendAsyncMessage("test:paint:done"),
      { once: true }
    );
    let style = content.document.body.style;
    style.background = style.background ? "" : "red";
  });
`;

// Gives the <browser> element of a chrome page its methods (messageManager,
// docShellIsActive, fixupAndLoadURIString).
ChromeUtils.importESModule(
  "resource://gre/modules/CustomElementsListener.sys.mjs"
);

async function openRemoteBrowser() {
  let system = Services.scriptSecurityManager.getSystemPrincipal();
  // A real window: a windowless browser has no compositor, so its tab never
  // has layers.
  // xpcshell starts without the object that creates windows for the window
  // watcher.
  Services.ww.setWindowCreator(
    Cc["@mozilla.org/toolkit/app-startup;1"].getService(Ci.nsIWindowCreator)
  );
  let win = Services.ww.openWindow(
    null,
    "chrome://extensions/content/dummy.xhtml",
    "_blank",
    "chrome,dialog=no,all,remote,width=400,height=400",
    null
  );
  await TestUtils.waitForCondition(
    () =>
      win.document?.location.href.endsWith("dummy.xhtml") &&
      win.document.readyState == "complete",
    "the chrome window loaded"
  );

  let doc = win.document;
  let browser = doc.createXULElement("browser");
  browser.setAttribute("type", "content");
  browser.setAttribute("remote", "true");
  browser.setAttribute("style", "width: 300px; height: 300px");
  let frameLoader = new Promise(resolve =>
    browser.addEventListener("XULFrameLoaderCreated", resolve, { once: true })
  );
  doc.documentElement.appendChild(browser);
  browser.getBoundingClientRect();
  await frameLoader;
  browser.messageManager.loadFrameScript(
    "data:," + encodeURIComponent(FRAME_SCRIPT),
    true
  );
  browser.fixupAndLoadURIString("data:text/html,<p>layers</p>", {
    triggeringPrincipal: system,
  });
  browser.docShellIsActive = true;
  return { win, browser };
}

add_task(async function test_superseded_stop_does_not_win() {
  do_get_profile();
  // Without it there is no hang monitor, so no second channel.
  Services.prefs.setBoolPref("dom.ipc.reportProcessHangs", true);
  Services.prefs.setBoolPref("browser.tabs.remote.force-paint", false);
  registerCleanupFunction(() => {
    Services.prefs.clearUserPref("dom.ipc.reportProcessHangs");
    Services.prefs.clearUserPref("browser.tabs.remote.force-paint");
  });

  let { win, browser } = await openRemoteBrowser();
  let tab = browser.frameLoader.remoteTab;
  await TestUtils.waitForCondition(() => tab.hasLayers, "the tab has layers");

  // Good order: each request is applied before the next one is made.
  tab.renderLayers = false;
  await TestUtils.waitForCondition(() => !tab.hasLayers, "layers dropped");
  for (let i = 0; i < 20; i++) {
    await ask(browser, "test:ping");
  }
  tab.renderLayers = true;
  await TestUtils.waitForCondition(() => tab.hasLayers, "layers are back");
  await ask(browser, "test:paint");

  // Wrong order: "stop" then at once "render", with no content JS in between.
  tab.renderLayers = false;
  tab.renderLayers = true;
  for (let i = 0; i < 20; i++) {
    await ask(browser, "test:ping");
  }

  // One of two facts ends the wait: a paint made after the old request had its
  // chance to run, or the parent seeing the layers gone. A hidden tab cannot
  // paint, so the second cannot be missed.
  let painted = false;
  ask(browser, "test:paint").then(() => (painted = true));
  await TestUtils.waitForCondition(
    () => painted || !tab.hasLayers,
    "a paint, or the layers gone"
  );
  Assert.ok(tab.hasLayers, "a superseded stop request does not win");

  win.close();
});
