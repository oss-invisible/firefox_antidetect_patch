// A tab runs two animations while its page loads (the throbber and the burst).
// On a display the core started (zoom.stealth.display.core_owned) nobody looks
// at them and, with occlusion tracking off, drawing them at every refresh is a
// large part of what the GPU process does while pages load. The browser windows
// of such a display load a sheet that hides the two. It hides them and no more:
// an animation that is taken away stops the frame clock, and a page reads that.
// On the user's own screen no sheet is loaded.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWorld } from './_engine.mjs';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = rel => fs.readFileSync(path.join(JUGGLER, rel), 'utf8');
const SHEET = 'resource://gre/modules/juggler/content/quiet-throbber.css';
const PREF = 'zoom.stealth.display.core_owned';

function worldOfADisplay(coreOwned) {
  const world = buildWorld();
  if (coreOwned !== undefined)
    world.Services.prefs.user.set(PREF, coreOwned);
  return world;
}

test('a browser window of a display the core started loads the sheet once', async () => {
  const world = worldOfADisplay(true);
  const windows = [await world.engine.openWindow(), await world.engine.openWindow()];
  for (const win of windows)
    assert.deepEqual(win.windowUtils.sheets, [[SHEET, win.windowUtils.USER_SHEET]]);
  // The window is announced a second time when its delayed startup finishes.
  const [win] = windows;
  win.docShell = { treeOwner: { QueryInterface() { return this; }, getInterface() { return null; } } };
  world.Services.obs.notifyObservers(win, 'browser-delayed-startup-finished');
  assert.equal(win.windowUtils.sheets.length, 1);
});

test("a window on the user's own screen loads no sheet", async () => {
  for (const coreOwned of [false, undefined]) {
    const win = await worldOfADisplay(coreOwned).engine.openWindow();
    assert.deepEqual(win.windowUtils.sheets, [], String(coreOwned));
  }
});

test('the sheet hides the two animated boxes and does nothing else', () => {
  const css = read('content/quiet-throbber.css').replace(/\/\*[\s\S]*?\*\//g, '').trim();
  const rule = css.match(/^([^{}]+)\{([^{}]*)\}$/);
  assert.ok(rule, 'one rule and no other: ' + css);
  assert.deepEqual(rule[1].split(',').map(part => part.trim()), ['.tab-throbber::before', '.tab-loading-burst::before']);
  assert.deepEqual(rule[2].split(';').map(part => part.trim()).filter(Boolean), ['visibility: hidden !important']);
  assert.match(read('moz.build'), /"content\/quiet-throbber\.css",/);
});
