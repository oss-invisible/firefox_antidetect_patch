"use strict";

// PROBE: what the windowless page can do, one line in the verdict.
add_task(async function test_probe() {
  do_get_profile();
  const system = Services.scriptSecurityManager.getSystemPrincipal();
  const browser = Services.appShell.createWindowlessBrowser(false);
  browser.docShell.createAboutBlankDocumentViewer(system, system);
  browser.docShell
    .QueryInterface(Ci.nsIBaseWindow)
    .setPositionAndSize(0, 0, 800, 600, 0);
  const win = browser.document.defaultView;
  const out = [];
  const t = (name, fn) => {
    try {
      out.push(`${name}=${fn()}`);
    } catch (e) {
      out.push(`${name}!${e.name}`);
    }
  };
  const u = win.windowUtils;
  t("rect", () => JSON.stringify(win.document.documentElement.getBoundingClientRect()));
  t("inner", () => win.innerWidth);
  t("scale", () => u.screenPixelsPerCSSPixel);
  t("toScreen", () => u.toScreenRect(0, 0, 1, 1).width);
  t("send", () => u.sendMouseEvent("mousemove", 10, 10, 0, 0, 0));
  t("synth", () => win.synthesizeMouseEvent?.("mousemove", 10, 10, {}, {}));
  t("jmove", () => u.jugglerSendMouseEvent("mousemove", null, 10, 10, 0, 0, 0, 0, 0));
  t("wheelPx", () => u.sendWheelEvent(10, 10, 0, 3, 0, 0, 0, 0, 0, 0));
  t("wheelLine", () => u.sendWheelEvent(10, 10, 0, 3, 0, 1, 0, 0, 1, 0));
  Assert.ok(false, out.join(" ; "));
  browser.close();
});
