// RULE: the humanized movement reaches the page as a mouse reports it: one point per period of the declared mouse, each at
// its own time, and no point when the mouse has not moved.
//
// Retail Firefox on Windows gives a page one pointermove per frame and the reports of the frame in getCoalescedEvents(): two
// at 125 Hz, eight at 500 Hz. The humanized path sent one point every 16 to 32 ms, so each frame held one report; it also
// sent a point again when its curve had not moved by a pixel, which a mouse does not do.
//
// What this test does, from the tree and without a browser: it runs the real `_stealthfoxHumanize.trajectory` with given
// prefs, and the real `_dispatchMouseEvent` on a handler whose door records each call at the time of a clock the test
// moves.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { withArrival } from './_arrival.mjs';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'protocol/PageHandler.js'), 'utf8');

// The text of a method of PageHandler (two spaces).
function methodText(code, name) {
  const at = code.search(new RegExp('^  (?:async )?' + name + '[(]', 'm'));
  assert.ok(at >= 0, name + ' is a method of PageHandler');
  const open = code.indexOf('{', code.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < code.length; i++) {
    if (code[i] === '{') depth++;
    else if (code[i] === '}' && --depth === 0)
      return code.slice(at, i + 1);
  }
  throw new Error('unbalanced ' + name);
}

function humanizeObject(prefs) {
  const at = source.indexOf('const _stealthfoxHumanize = {');
  assert.ok(at >= 0, 'the humanized path is in PageHandler.js');
  const end = source.indexOf('\n};\n', at);
  assert.ok(end > at, 'the object of the humanized path ends');
  const read = (name, fallback) => name in prefs ? prefs[name] : fallback;
  const Services = {prefs: {getIntPref: read, getBoolPref: read, getCharPref: read}};
  return new Function('Services', 'return ' + source.slice(at + 'const _stealthfoxHumanize = '.length, end + 2) + ';')(Services);
}

function handler(humanize, clock) {
  const calls = [];
  const names = ['_pagePixels', '_dispatchMouseEvent', '_sendMouseEvent', '_keepOwnEventId', '_disposeDragGestureWatcher', '_watchPopupOpenedByPress',
    '_dropPopupWatch', '_waitForPopupOfPress', '_pressOnArrival', '_endPress', '_watchRollupOfPress', '_pressAckOf', '_holdReleaseForItsPress', '_sendDragEvent', '_sendDragMove'];
  const methods = names.map(name => methodText(source, name)).join(',\n');
  const make = new Function('EventWatcher', '_stealthfoxHumanize', 'setTimeout', 'clearTimeout', 'dump', 'tracePageHandler', 'POPUP_SHOWN_WAIT_MS', 'return {\n' + methods + '\n};');
  class EventWatcher { dispose() {} }
  // A timer fires when the clock has moved by its delay.
  const later = (fn, ms) => { clock.now += ms || 0; fn(); return 0; };
  const object = make(EventWatcher, humanize, later, () => {}, () => {}, () => {}, 1000);
  const browser = {isRemoteBrowser: true, getBoundingClientRect: () => ({left: 0, top: 0, width: 1920, height: 1080})};
  const door = {
    DEFAULT_MOUSE_POINTER_ID: 1,
    jugglerSendMouseEvent: (type, target, x, y) => { calls.push({at: clock.now, x, y}); return calls.length; },
  };
  Object.assign(object, {
    _awaitFirstPaint: async () => {},
    _deliver: (ticket, turn) => turn({waits: 0, unknown: true}),
    _ownEventIds: new Set(),
    _dragGestureWatcher: null,
    _isDragging: false,
    _pendingEventWatchers: [],
    _pageEventSink: {},
    _contentPage: {send: async () => ({zoom: 1})},
    _pageTarget: {
      _linkedBrowser: browser,
      _window: {windowUtils: door, devicePixelRatio: 1, document: {addEventListener() {}, removeEventListener() {}}},
      activateAndRun: async fn => await fn(),
      linkedBrowser: () => browser,
    },
    _adoptDragSessionIfStarted: async () => {},
    _endGesture() {},
    _lastPress: null,
    _chromeHandledEvents: new Set(),
    _whenInputHit: () => Promise.resolve(),
    _awaitBounded: async promise => { await promise; return 'done'; },
    _awaitInputHandled: async () => null,
    _parentDragSession: () => null,
    _dragStarted: () => false,
  });
  withArrival(object);
  return {h: object, calls};
}

const ticket = {mustWait: () => false, release() {}, tagged: false, birthToDeclare: () => 0, birthBefore: () => 0};
const move = (x, y) => ({type: 'mousemove', x, y, button: 0, clickCount: 0, modifiers: 0, buttons: 0});

test('a movement has one point per period of the mouse, and lasts as long at every rate', () => {
  for (const period of [8, 2]) {
    const humanize = humanizeObject({'stealthfox.humanize.stepMs': 32, 'zoom.stealth.input.report_period_ms': period});
    const made = humanize.trajectory(100, 500, 896, 500, 1.5);
    // floor(1500 / 32) = 46 steps of 32 ms, the most maxTime allows for this length.
    assert.equal(made.periodMs, period);
    assert.equal(made.length, 46 * 32 / period);
  }
});

test('a mouse that declares no period reports at 125 Hz', () => {
  assert.equal(humanizeObject({}).reportPeriodMs(), 8);
});

test('each point leaves at its time from the start, and a mouse that has not moved sends nothing', async () => {
  const humanize = {
    enabled: () => true,
    trajectory: () => Object.assign([[0, 0], [10, 0], [10.2, 0], [20, 0], [30, 0], [50, 40]], {periodMs: 8}),
    maxTimeS: () => 1,
    stepMs: () => 10,
    _gauss: () => 0,
  };
  const clock = {now: 1000};
  const {h, calls} = handler(humanize, clock);
  const realNow = Date.now;
  Date.now = () => clock.now;
  try {
    await h._dispatchMouseEvent(move(50, 40), null, ticket);
  } finally {
    Date.now = realNow;
  }
  assert.deepEqual(calls.map(call => [call.at - 1000, call.x, call.y]), [[0, 10, 0], [16, 20, 0], [24, 30, 0], [32, 50, 40]]);
});
