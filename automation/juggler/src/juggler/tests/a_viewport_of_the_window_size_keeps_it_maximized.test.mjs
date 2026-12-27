// A viewport of the size the window already has resizes nothing: window.resizeBy(0, 0)
// leaves the maximized mode (AppWindow::MoveResize, size-only), and a window of the
// maximized size in the normal mode has the declared frame of a normal window, so its
// client area is 8 rows taller than the maximized one and a video of the window ends
// in an empty band.
//
// The statements of TargetRegistry.updateViewportSize that resize and then move the
// window are run against a window that records its calls.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'TargetRegistry.js'), 'utf8');

async function run({ inner, viewport, bar = 85, barAfter = bar, maximized = true, stealthW = 1920, told = [] }) {
  const m = source.match(/\n {6}const dw = [\s\S]*?this\._moveOntoDeclaredOrigin\(\);\n/);
  assert.ok(m, 'the resize and the move are gone from TargetRegistry.updateViewportSize');
  const AsyncFunction = (async () => {}).constructor;
  const statements = new AsyncFunction('width', 'height', 'toolbarTop', 'stealthW', 'bars', m[0]);
  const follow = source.match(/\n {2}_followViewport\(dw, dh\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(follow, '_followViewport not found');
  const taken = source.match(/\n {2}_heightTakenByBars\(\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(taken, '_heightTakenByBars not found');
  const resizes = [];
  let moved = false;
  // The state stays what it was: a window manager that has not answered yet.
  const win = {
    innerWidth: inner[0], innerHeight: inner[1], STATE_MAXIMIZED: 1, windowState: maximized ? 1 : 3,
    document: { documentElement: { getAttribute: () => null } },
    resizeBy(x, y) { resizes.push([x, y]); this.innerWidth += x; this.innerHeight += y; },
  };
  const target = {
    _followViewport: new Function(`return ({${follow[0]}})._followViewport;`)(),
    _heightTakenByBars: new Function(`return ({${taken[0]}})._heightTakenByBars;`)(),
    _window: win,
    _browserContext: { defaultViewportIsDeclared: true },
    _linkedBrowser: {
      closest: () => ({ getBoundingClientRect: () => ({ y: barAfter }) }),
      browsingContext: { stealthWindowFollowsViewport: (chose, compact, resizes) => told.push(resizes) },
    },
    _awaitContentSize: async () => {},
    _moveOntoDeclaredOrigin: () => { moved = true; },
  };
  // No notification bar: see a_notification_bar_takes_its_height_from_the_pinned_content.test.mjs.
  await statements.call(target, viewport[0], viewport[1], bar, stealthW, 0);
  return { resizes, moved };
}

test('the viewport of the maximized window resizes nothing and does not move it', async () => {
  assert.deepEqual(await run({ inner: [1920, 1032], viewport: [1920, 947] }), { resizes: [], moved: false });
});

test('less than a whole pixel is nothing: resizeBy takes integers', async () => {
  const out = await run({ inner: [1536, 816], viewport: [1536, 730.5], bar: 85.25 });
  assert.deepEqual(out, { resizes: [], moved: false });
});

test('a bar that changed by less than a whole pixel resizes nothing', async () => {
  const out = await run({ inner: [1920, 1032], viewport: [1920, 947], barAfter: 85.4 });
  assert.deepEqual(out, { resizes: [], moved: false });
});

test('a viewport the client chose resizes by the difference, on either axis', async () => {
  const at = async viewport => (await run({ inner: [1920, 1032], viewport, maximized: false })).resizes;
  assert.deepEqual(await at([1280, 720]), [[-640, -227]]);
  assert.deepEqual(await at([1920, 720]), [[0, -227]]);
  assert.deepEqual(await at([1280, 947]), [[-640, 0]]);
});

test('the window is told whether the viewport resizes it', async () => {
  const told = [];
  await run({ inner: [1920, 1032], viewport: [1920, 947], told });
  await run({ inner: [1920, 1032], viewport: [1280, 720], told });
  await run({ inner: [1920, 1032], viewport: [1920, 720], told });
  assert.deepEqual(told, [false, true, true]);
});

test('after a resize the window moves, even while its state still reads maximized', async () => {
  assert.equal((await run({ inner: [1920, 1032], viewport: [1280, 720] })).moved, true);
  const bar = await run({ inner: [1920, 1032], viewport: [1920, 947], barAfter: 89 });
  assert.deepEqual(bar, { resizes: [[0, 4]], moved: true });
});

test('a window that is not maximized moves, resized or not', async () => {
  assert.equal((await run({ inner: [1920, 1032], viewport: [1920, 947], maximized: false })).moved, true);
});
