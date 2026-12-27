// RULE: every resize of a browser window Juggler makes is told to the parent BEFORE it happens, so the window declared
// to a page follows the real one. PageTarget._followViewport does both, and no other code of juggler/ sizes a window:
// a call site that does not tell leaves a real window restored and a declared one maximized.
//
// Firefox picks the UI density from the window's height, so the bar above the content can change with a resize, and
// the window is then sized again. A viewport that resizes nothing at first and then meets a changed bar is a resize
// too.
//
// What this test does, without a browser: it reads every file of juggler/ for a call that sizes a window, and runs
// TargetRegistry.updateViewportSize, taken whole from the tree, against a window that records what reaches it.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'TargetRegistry.js'), 'utf8');
const FOLLOW = /\n {2}_followViewport\(dw, dh\) \{[\s\S]*?\n {2}\}\n/;
const SIZES_A_WINDOW = /\b(?:resizeBy|resizeTo|sizeToContent|setSize|setPositionAndSize)\s*\(|\b(?:outer|inner)(?:Width|Height)\s*=(?!=)/g;

function scripts(dir) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap(entry => {
    if (entry.isDirectory())
      return entry.name === 'tests' ? [] : scripts(path.join(dir, entry.name));
    return /\.(m?js)$/.test(entry.name) ? [path.join(dir, entry.name)] : [];
  });
}

// The calls that size a window outside _followViewport, in the code of one file.
function outside(text) {
  const code = text.replace(FOLLOW, '\n').split('\n').filter(line => !/^\s*(\/\/|\*|\/\*)/.test(line)).join('\n');
  return code.match(SIZES_A_WINDOW) ?? [];
}

test('juggler sizes a window in _followViewport only', () => {
  const files = scripts(JUGGLER);
  assert.ok(files.length > 10, 'juggler was not read');
  const found = files.flatMap(file => outside(fs.readFileSync(file, 'utf8')).map(
      call => `${path.relative(JUGGLER, file)}: ${call}`));
  assert.deepEqual(found, []);
  const follow = source.match(FOLLOW);
  assert.ok(follow, '_followViewport not found');
  const told = follow[0].indexOf('stealthWindowFollowsViewport(');
  const resized = follow[0].indexOf('this._window.resizeBy(dw, dh)');
  assert.ok(told !== -1 && resized !== -1 && told < resized, 'told, then resized');
});

test('a resize written anywhere else is found', () => {
  assert.deepEqual(outside(source + '\n    this._window.resizeBy(0, 4);\n'), ['resizeBy(']);
  assert.deepEqual(outside('  win.outerWidth = 500;\n  if (win.innerWidth === 500) {}\n'), ['outerWidth =']);
});

async function run({ viewport, inner = [1920, 1032], barAfter = 85, densityAfter = null }) {
  const m = source.match(/\n {2}async updateViewportSize\(\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(m, 'updateViewportSize not found');
  // Without the method the code under test resizes by itself, and what reaches the window still says so.
  const taken = source.match(/\n {2}_heightTakenByBars\(\) \{[\s\S]*?\n {2}\}\n/);
  assert.ok(taken, '_heightTakenByBars not found');
  const methodsOf = [m[0], source.match(FOLLOW)?.[0], taken[0]].filter(Boolean).join(',');
  const size = { width: viewport[0], height: viewport[1] };
  const make = new Function('waitForWindowReady', 'pinnedViewportSize', 'Preferences', `return ({${methodsOf}});`);
  const methods = make(async () => {}, () => size, { get: (name, fallback) => fallback });
  const calls = [];
  let bar = 85, density = null;
  const stack = { style: { setProperty() {} }, getBoundingClientRect: () => ({ y: bar }) };
  await methods.updateViewportSize.call({
    updateDPPXOverride() {},
    _followViewport: methods._followViewport,
    _heightTakenByBars: methods._heightTakenByBars,
    _viewportSize: size,
    _browserContext: { defaultViewportIsDeclared: true },
    _linkedBrowser: {
      style: { setProperty() {} },
      closest: () => stack,
      browsingContext: {
        stealthWindowFollowsViewport: (chose, compact, resizes) => calls.push(['told', compact, resizes]),
      },
    },
    _window: {
      innerWidth: inner[0], innerHeight: inner[1],
      document: { documentElement: { getAttribute: name => name === 'uidensity' ? density : null } },
      resizeBy(x, y) { calls.push(['resize', x, y]); this.innerWidth += x; this.innerHeight += y; },
    },
    // The bar Firefox shows is the new one once the content has its size.
    _awaitContentSize: async () => { bar = barAfter; density = densityAfter; },
    _moveOntoDeclaredOrigin() {},
  });
  return calls;
}

test('a bar that changes after a viewport that resizes nothing is a resize the parent is told of', async () => {
  assert.deepEqual(await run({ viewport: [1920, 947], barAfter: 89 }),
      [['told', false, false], ['told', false, true], ['resize', 0, 4]]);
});

test('each of the two resizes is told before it happens', async () => {
  assert.deepEqual(await run({ viewport: [1280, 720], barAfter: 89 }),
      [['told', false, true], ['resize', -640, -227], ['told', false, true], ['resize', 0, 4]]);
});

test('the second resize is told with the density of the bar the window shows then', async () => {
  assert.deepEqual(await run({ viewport: [1280, 300], barAfter: 77, densityAfter: 'compact' }),
      [['told', false, true], ['resize', -640, -647], ['told', true, true], ['resize', 0, -8]]);
});

test('a bar that does not change asks for no second resize', async () => {
  assert.deepEqual(await run({ viewport: [1920, 947] }), [['told', false, false]]);
});
