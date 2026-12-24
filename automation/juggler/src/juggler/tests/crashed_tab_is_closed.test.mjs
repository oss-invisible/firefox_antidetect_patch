// A tab whose content process crashed is closed once the client is told.
//
// Disposing the target is not enough: a tab that stays keeps its memory until the browser exits and no command
// reaches it. The exception is the only window of a persistent context, where closing it would quit the browser.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const code = rel => fs.readFileSync(path.join(JUGGLER, rel), 'utf8')
    .replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');

test('only a browser that does not survive its last window keeps the tab', () => {
  const registry = code('TargetRegistry.js');
  const body = registry.slice(registry.indexOf('closeCrashedTab() {'));
  const method = body.slice(0, body.indexOf('\n  }\n') + 4);
  assert.match(method, /!this\._registry\._survivesLastWindow/);
  assert.match(method, /removeTab\(this\._tab, \{ skipPermitUnload: true \}\)/);
  // The flag is Juggler's -silent, which holds the browser in the
  // last-window-closing survival area.
  assert.match(code('components/Juggler.js'), /new TargetRegistry\(\{ survivesLastWindow: this\._silent \}\)/);
});

test('disposing a target leaves the window, the tab and the browser that closeCrashedTab reads right after', () => {
  const registry = code('TargetRegistry.js');
  const start = registry.indexOf('export class PageTarget');
  const body = registry.slice(registry.indexOf('  dispose() {', start));
  const dispose = body.slice(0, body.indexOf('\n  }\n') + 4);
  assert.doesNotMatch(dispose, /this\._(?:gBrowser|tab|window|linkedBrowser)\s*=/);
  // What closeCrashedTab reads is what dispose must not have taken away.
  const crashed = registry.slice(registry.indexOf('closeCrashedTab() {'));
  assert.match(crashed.slice(0, crashed.indexOf('\n  }\n')), /this\._gBrowser[\s\S]*this\._tab/);
});
