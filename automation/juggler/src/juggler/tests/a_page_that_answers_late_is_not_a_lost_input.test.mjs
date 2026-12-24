// RULE: the time of a wait that confirms an input only tells a lost input from a page that answers: it is the time a client gives an action by default, 30 s, never a guess at how fast a page is.
//
// It was 5 s. With thirty pages opened at once on four cores the answer to a mouse event took up to 3.4 s, and one click of them went past 5 s: the click failed ("the page did not handle mouse
// event 156 within 5 s") on a page that was only slow, where Playwright waits for the timeout of the action. A wait that only delays an input keeps its 5 s: at the bound the input goes.
//
// This test takes the real `_awaitBounded` and its callers out of PageHandler.js.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'protocol/PageHandler.js'), 'utf8').replace(/\r\n/g, '\n');
const handlerSource = source.slice(source.indexOf('export class PageHandler'));

function methodText(header) {
  const at = handlerSource.indexOf('\n  ' + header);
  assert.ok(at >= 0, header + ' is a method of PageHandler');
  const open = handlerSource.indexOf('{\n', handlerSource.indexOf(') {', at));
  return handlerSource.slice(at, handlerSource.indexOf('\n  }\n', open) + 4);
}

function page() {
  const timers = [];
  const make = new Function('helper', 'PageTarget', 'setTimeout', 'clearTimeout', 'dump', 'tracePageHandler', 'return {\n' +
      ['async _awaitBounded(', 'async _awaitInputHandled(', 'async _holdReleaseForItsPress('].map(methodText).join(',\n') + '\n};');
  const h = make({on: () => ({}), removeListeners() {}}, {Events: {DialogOpened: 'dialog'}},
      (fn, ms) => timers.push({fn, ms}) - 1, id => { timers[id].cleared = true; }, () => {}, () => {});
  Object.assign(h, {
    _pageTarget: {dialogs: () => []},
    _handledByTheBrowserWindow: () => false, _waitForPopupOfPress: async () => {},
    _contentChannel: {armedEntry: () => undefined, takeArmed() {}},
    _landingVerdict: () => 'a verdict',
  });
  return {h, timers};
}

test('a mouse event the page answers late is handled: nothing ends its wait before 30 s', async () => {
  const {h, timers} = page();
  let answer;
  h._whenInputHit = () => new Promise(resolve => { answer = resolve; });
  const handled = h._awaitInputHandled(156, 'mousedown', undefined);
  assert.deepEqual(timers.map(t => t.ms), [30000]);
  answer();
  assert.equal(await handled, 'a verdict');
  assert.equal(timers[0].cleared, true);
});

test('a mouse event nothing answers is an error that says how long it waited', async () => {
  const {h, timers} = page();
  h._whenInputHit = () => new Promise(() => {});
  const handled = h._awaitInputHandled(156, 'mousedown', undefined);
  timers[0].fn();
  await assert.rejects(handled, /^Error: the page did not handle mouse event 156 within 30 s$/);
});

test('the wheel confirms its event with the same wait', () => {
  assert.match(handlerSource, /await this\._awaitBounded\(deliveredP, 'the wheel event'\);/);
});

test('a wait that only delays an input lasts 5 s and lets it go', async () => {
  const {h, timers} = page();
  const waited = h._awaitBounded(new Promise(() => {}), 'the first paint of the document', {throwOnExpiry: false});
  assert.deepEqual(timers.map(t => t.ms), [5000]);
  timers[0].fn();
  assert.equal(await waited, 'expired');
  const release = h._holdReleaseForItsPress({handled: new Promise(() => {})});
  assert.equal(timers[1].ms, 5000);
  timers[1].fn();
  await release;
});
