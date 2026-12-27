// The tap (juggler/nettap/) writes the network of a page on the pipe itself, so it has to know which frames the client
// has: PageHandler opens the gate of a frame once the client has it and nothing waits behind its `load`, and closes it
// while events of the frame wait. The records of a closed frame come back to PageHandler (PageNetwork.holdRecord), keep
// their place in the queue of the frame, and leave through PageNetwork.sendRecord, whole.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');

function load(file, scope, names) {
  const source = fs.readFileSync(path.join(ROOT, file), 'utf8').replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope);
  return scope.__names;
}

const anything = new Proxy(function () {}, { get: () => class {} });
const { PageHandler } = load('protocol/PageHandler.js', {
  Components: { classes: {}, interfaces: {}, utils: {}, results: {} },
  ChromeUtils: { importESModule: () => anything },
  dump: () => {},
}, ['PageHandler']);

// A handler with the fields the frame gate uses, as the constructor leaves them. `log` is what leaves for the pipe, in
// order (events of the client and records of the tap), with the moves of the gate among them.
function pageHandler() {
  const log = [];
  const handler = Object.create(PageHandler.prototype);
  handler._repliesHeld = new Set();
  handler._workersNotToldYet = new Map();
  handler._workers = new Map();
  handler._restoreBeingSaid = false;
  handler._session = { emitEvent: name => log.push(['event', name]) };
  handler._reportedFrameIds = new Set();
  handler._droppedFrameIds = new Set();
  handler._liveFrameIds = new Set();
  handler._parentOfFrame = new Map();
  handler._heldBackFrames = new Map();
  handler._frameNavigations = { forget() {} };
  handler._frameEventsBeforeFrame = new Map();
  handler._contextFrame = new Map();
  handler._contextsOfFrame = new Map();
  handler._pageNetwork = {
    setFrameGate: (frameId, open) => log.push(['gate', frameId, open]),
    sendRecord: record => log.push(['record', record]),
  };
  return { handler, log };
}

// The record of the tap is not a plain object: the handler has it through a wrapper that carries the requestId.
const record = requestId => ({ requestId });
const held = (handler, name, tapRecord, frameId) =>
  handler._handleNetworkEvent(name, { tapRecord, requestId: tapRecord.requestId }, frameId);
const load_ = frameId => ({ frameId, name: 'load' });

test('the gate of a frame opens once the client has it and what waited for it has left, in order', () => {
  const { handler, log } = pageHandler();
  const request = record('r1'), response = record('r1');
  held(handler, 'Network.requestWillBeSent', request, 'subframe-2');
  held(handler, 'Network.responseReceived', response, 'subframe-2');
  assert.deepEqual(log, [], 'nothing leaves and the gate is closed while the client has no frame');
  handler._onFrameAttached({ frameId: 'subframe-2', parentFrameId: 'mainframe-1' });
  assert.equal(log.length, 4);
  assert.deepEqual(log[0], ['event', 'Page.frameAttached']);
  assert.equal(log[1][1], request, 'the record itself, not a copy');
  assert.equal(log[2][1], response);
  assert.deepEqual(log[3], ['gate', 'subframe-2', true], 'open only after what waited has left');
});

test('a `load` behind its barrier closes the gate, and it opens once what waited has left', async () => {
  const { handler, log } = pageHandler();
  handler._onFrameAttached({ frameId: 'subframe-2', parentFrameId: 'mainframe-1' });
  handler._framesToAskBelow = () => ['subframe-3'];
  let answer;
  handler._contentPage = { send: () => new Promise(resolve => answer = resolve) };
  log.length = 0;
  handler._emitFrameKeyed('Page.eventFired', load_('subframe-2'), 'subframe-2');
  assert.deepEqual(log, [['gate', 'subframe-2', false]]);
  const finished = record('r2');
  held(handler, 'Network.requestFinished', finished, 'subframe-2');
  assert.deepEqual(log, [['gate', 'subframe-2', false]], 'the record waits behind the load');
  answer();
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(log.slice(1), [
    ['event', 'Page.eventFired'],
    ['record', finished],
    ['gate', 'subframe-2', true],
  ]);
});

test('a frame that detaches with a queue says the ends of its requests, then goes, and its gate follows', () => {
  const { handler, log } = pageHandler();
  handler._onFrameAttached({ frameId: 'subframe-2', parentFrameId: 'mainframe-1' });
  handler._framesToAskBelow = () => ['subframe-3'];
  handler._contentPage = { send: () => new Promise(() => {}) };
  handler._emitFrameKeyed('Page.eventFired', load_('subframe-2'), 'subframe-2');
  const finished = record('r3'), unheard = record('r4');
  held(handler, 'Network.requestFinished', finished, 'subframe-2');
  held(handler, 'Network.requestWillBeSent', unheard, 'subframe-2');
  held(handler, 'Network.requestFinished', record('r4'), 'subframe-2');
  log.length = 0;
  handler._onFrameDetached('subframe-2');
  assert.deepEqual(log, [
    ['record', finished],
    ['event', 'Page.frameDetached'],
    ['gate', 'subframe-2', true],
  ], 'a request whose start the client never had says no end; what comes late goes out, as it always did');
});

test('a record of a frame dropped before the client had it goes nowhere', () => {
  const { handler, log } = pageHandler();
  handler._droppedFrameIds.add('subframe-9');
  held(handler, 'Network.requestWillBeSent', record('r5'), 'subframe-9');
  assert.deepEqual(log, []);
});
