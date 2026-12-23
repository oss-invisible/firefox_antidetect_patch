// RULE: only the start of a gesture brings a page to the front. The release of a key or of a button does not: a popup
// that the press opened stays in front, and the page that opened it gets no focus back. A key let go behind the popup
// makes no event in that page; its text input processor lets a modifier go, so the next key is not typed with it.
//
// The methods are the real ones, taken out of TargetRegistry.js, PageHandler.js and PageAgent.js, run against fakes of
// the window, the tab browser, the mux and the text input processor.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = file => fs.readFileSync(path.join(JUGGLER, file), 'utf8');
const registry = read('TargetRegistry.js');
const handler = read('protocol/PageHandler.js');
const agent = read('content/PageAgent.js');

// The text of a method from its name (with the words before it) to the brace that closes it.
function methodText(source, head) {
  const at = source.indexOf('\n  ' + head);
  assert.ok(at >= 0, head + ' is a method');
  const parameters = source.indexOf(') {\n', at);
  let depth = 0;
  for (let i = source.indexOf('{', parameters); i < source.length; i++) {
    if (source[i] === '{') depth++;
    else if (source[i] === '}' && --depth === 0)
      return source.slice(at, i + 1);
  }
  throw new Error('unbalanced ' + head);
}

// A page in a window of its own. `world.front` is what a person has in front: the page's window, or the popup.
function page() {
  const world = {sent: [], focusCalls: 0};
  const window = {focus: () => { world.focusCalls++; world.front = window; }};
  const tab = {linkedBrowser: {documentGlobal: {gBrowser: null}}};
  tab.linkedBrowser.documentGlobal.gBrowser = {selectedTab: tab};
  world.front = window;
  const Services = {focus: {get activeWindow() { return world.front; }}};
  const notifications = {tmpl: null};
  const target = new Function('Services', 'helper', 'globalTabAndWindowActivationChain', 'return {\n' +
      (registry.includes('\n  isInFront()') ? methodText(registry, 'isInFront()') + ',\n' : '') +
      methodText(registry, 'async activateAndRun(') + '\n};')(Services, {}, Promise.resolve());
  target._tab = tab;
  target._window = window;
  target._notifications = notifications;
  const object = new Function('return {\n' +
      methodText(handler, "async ['Page.dispatchKeyEvent'](") +
      ['_releaseBehind(', '_heldKey('].filter(name => handler.includes('\n  ' + name)).map(name => ',\n' + methodText(handler, name)).join('') + '\n};')();
  object._isDragging = false;
  object._keyRoots = new Map();
  object._pageTarget = target;
  object._passInputGate = async () => {};
  object._focusedRootId = () => world.focusedRoot;
  object._contentChannel = {sendTo: async (root, namespace, method, event) => { world.sent.push({root, event}); }};
  world.focusedRoot = 10;
  world.popup = {};
  world.key = (type, key = 'Enter', code = key) => object['Page.dispatchKeyEvent']({type, key, code});
  return world;
}

test('the release of the key that opened a popup does not bring the opener back to the front', async () => {
  const w = page();
  await w.key('keydown');
  w.front = w.popup;            // the keydown clicked a button: a popup is in front
  w.focusedRoot = 99;
  await w.key('keyup');
  assert.equal(w.front, w.popup, 'the opener came back in front of its popup');
  assert.equal(w.focusCalls, 1, 'only the keydown focused the window');
  assert.equal(w.sent[1].event.behind, true, 'the page is told the key is let go behind');
  assert.equal(w.sent[1].root, 10, 'the release goes to the process that took the keydown');
});

test('a keydown brings the page to the front, and its release in front is delivered as ever', async () => {
  const w = page();
  w.front = w.popup;
  await w.key('keydown');
  assert.notEqual(w.front, w.popup, 'the keydown did not bring the page to the front');
  await w.key('keyup');
  assert.ok(!w.sent[1].event.behind);
  assert.equal(w.sent[1].root, 10);
});

test('behind, the text input processor lets a modifier go with no event, and nothing is done for another key', async () => {
  const names = /const MODIFIER_KEYS = new Set\((\[[\s\S]*?\])\);/.exec(agent);
  const calls = [];
  const tip = {KEY_DONT_DISPATCH_MODIFIER_KEY_EVENT: 16, setNextKeyLatency: () => {},
    keyup: (event, flags) => calls.push(['keyup', event.key, flags])};
  const object = new Function('MODIFIER_KEYS', 'return {\n' + methodText(agent, 'async _dispatchKeyEvent(') + '\n};')(
      new Set(names ? new Function('return ' + names[1])() : []));
  class KeyboardEvent { constructor(type, init) { this.key = init.key; } }
  const context = {textInputProcessor: () => tip, domWindow: () => ({KeyboardEvent, browsingContext: {top: {id: 7}}})};
  object._frameTree = {mainFrame: () => context};
  object._inputGate = () => ({enter: () => ({mustWait: () => false, tagged: false, release: () => {}})});
  const release = key => object._dispatchKeyEvent({type: 'keyup', key, code: key, keyCode: 16, location: 0,
    latency: 0, stroke: 's', at: 0, behind: true});
  await release('Shift');
  await release('Enter');
  assert.deepEqual(calls, [['keyup', 'Shift', 16]]);
});
