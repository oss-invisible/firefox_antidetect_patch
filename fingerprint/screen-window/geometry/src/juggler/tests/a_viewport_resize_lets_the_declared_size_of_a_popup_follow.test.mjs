// RULE: a viewport the client sets resizes a popup from the browser window, so the size declared for it at birth ends
// there: the parent tells the popup's browsing context BEFORE the resize, and its outer size is the client plus the
// declared frame again. Left alone, a popup born 500x400 and set to 300x200 would read outerWidth 500 with innerWidth
// 300, a frame no Windows window has.
//
// What this test does, without a browser: TargetRegistry.updateViewportSize, taken whole from the tree, runs against a
// window and a browser that record what reaches them. What a page reads is the wrapper's end-to-end test.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'TargetRegistry.js'), 'utf8');

async function run({ chosen = true, declared = true, density = null, inner = [500, 485] }) {
  const m = source.match(/\n {2}async updateViewportSize\(\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(m, 'updateViewportSize not found');
  const follow = source.match(/\n {2}_followViewport\(dw, dh\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(follow, '_followViewport not found');
  const taken = source.match(/\n {2}_heightTakenByBars\(\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(taken, '_heightTakenByBars not found');
  const size = { width: 300, height: 200 };
  const make = new Function('waitForWindowReady', 'pinnedViewportSize', 'Preferences', `return ({${m[0]},${follow[0]},${taken[0]}});`);
  const methods = make(async () => {}, () => size, { get: (name, fallback) => fallback });
  const calls = [];
  const stack = { style: { setProperty() {} }, getBoundingClientRect: () => ({ y: 85 }) };
  await methods.updateViewportSize.call({
    updateDPPXOverride() {},
    _followViewport: methods._followViewport,
    _heightTakenByBars: methods._heightTakenByBars,
    _viewportSize: chosen ? size : undefined,
    _browserContext: { defaultViewportIsDeclared: declared },
    _linkedBrowser: {
      style: { setProperty() {} },
      closest: () => stack,
      browsingContext: { stealthWindowFollowsViewport: (...args) => calls.push(['told', ...args]) },
    },
    _window: {
      innerWidth: inner[0], innerHeight: inner[1],
      document: { documentElement: { getAttribute: name => name === 'uidensity' ? density : null } },
      resizeBy(x, y) { calls.push(['resize', x, y]); this.innerWidth += x; this.innerHeight += y; },
    },
    _awaitContentSize: async () => {},
    _moveOntoDeclaredOrigin() {},
  });
  return calls;
}

test('the popup is told before its window is resized', async () => {
  assert.deepEqual(await run({}), [['told', true, false, true], ['resize', -200, -200]]);
});

test('the client chose the window unless the viewport is the declared default', async () => {
  const chose = async (chosen, declared) => (await run({ chosen, declared }))[0][1];
  assert.equal(await chose(true, true), true);
  assert.equal(await chose(true, false), true);
  assert.equal(await chose(false, false), true);
  assert.equal(await chose(false, true), false);
});

test('the popup is told the compact density of its window', async () => {
  assert.equal((await run({ density: 'compact' }))[0][2], true);
  assert.equal((await run({ density: 'touch' }))[0][2], false);
});

// A popup born maximized leaves that mode only if its window is resized: it is told which of the two happens.
test('the popup is told whether the viewport resizes its window', async () => {
  assert.equal((await run({}))[0][3], true);
  assert.equal((await run({ inner: [300, 400] }))[0][3], true);
  assert.equal((await run({ inner: [400, 285] }))[0][3], true);
  assert.deepEqual(await run({ inner: [300, 285] }), [['told', true, false, false]]);
});
