// RULE: a viewport the client sets resizes a popup from the browser window, so the size declared for it at birth ends
// there: the parent tells the popup's browsing context BEFORE the resize, and its outer size is the client plus the
// declared frame again. Left alone, a popup born 500x400 and set to 300x200 would read outerWidth 500 with innerWidth
// 300, a frame no Windows window has.
//
// What this test does, from the tree and without a browser: it reads updateViewportSize (TargetRegistry.js) and the
// chrome-only WebIDL. What a page reads is the wrapper's end-to-end test.

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = file => fs.readFileSync(path.join(TREE, file), 'utf8');

test('the popup is told before its window is resized', () => {
  const body = read('juggler/TargetRegistry.js').match(/async updateViewportSize\(\) \{[\s\S]*?\n {2}\}/);
  assert.ok(body, 'updateViewportSize not found');
  const told = body[0].search(/this\._linkedBrowser\.browsingContext\.stealthWindowFollowsViewport\(\s*!!this\._viewportSize \|\| !this\._browserContext\.defaultViewportIsDeclared,\s*this\._window\.document\.documentElement\.getAttribute\('uidensity'\) === 'compact'\);/);
  const resized = body[0].search(/this\._window\.resizeBy\(/);
  assert.notEqual(told, -1, 'the popup is not told');
  assert.ok(told < resized, 'the popup is told after the resize');
});

test('no page reaches the method', () => {
  assert.match(read('dom/chrome-webidl/BrowsingContext.webidl'), /\[ChromeOnly\] undefined stealthWindowFollowsViewport\(boolean aClientChose, boolean aCompact\);/);
});
