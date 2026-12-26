// RULE: no input of the client reaches a document before Firefox would let a person give it one, and no command of the
// client is lost by waiting for that (Stealthfox [F426]).
//
// Firefox drops the input of a user until the root document of a process has ticked three times and is 100 ms old
// (nsPresContext::UserInputEventsAllowed). Juggler's events pass that gate, so a page read a key, a move or a click
// that no person could have given it yet. The parent now waits for the gate, asked to Firefox in the process that will
// get the event: the mouse and the wheel look for it in their turn and wait for it outside the activation, which is one
// chain for every page; a content process answers {closed} to a key it would not take; an event a young document
// turned away (StealthJugglerAck.h says so in its ack) is sent once more, unless something newer of the page has gone.
//
// What this test does, from the tree and without a browser: it takes the real `_deliver`, `_awaitInputOpen`,
// `_notOpenYet`, `_sendAgain`, the mouse and wheel commands and the helpers of their acks out of PageHandler.js and runs
// them behind the real gate of the page (StrokeBirth), on a door that writes what it is given, an activation that is one
// chain for every page, a content process that answers when the test says, and a clock and timers the test moves: no time
// is waited for. The content side (`_takesNoUserInput`, `_awaitUserInput`) is taken out of PageAgent.js in the same way.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { settle } from './_turns.mjs';
import { StrokeBirth } from '../StrokeBirth.js';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = file => fs.readFileSync(path.join(JUGGLER, file), 'utf8');
const source = read('protocol/PageHandler.js');

const find = (code, pattern) => code.search(new RegExp('^  (?:async )?' + pattern + '[(]', 'm'));

function textAt(code, at) {
  const open = code.indexOf('{', code.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < code.length; i++) {
    if (code[i] === '{') depth++;
    else if (code[i] === '}' && --depth === 0)
      return code.slice(at, i + 1);
  }
  throw new Error('unbalanced method');
}

const methodsOf = (code, names) => names.filter(name => find(code, name) >= 0).map(name => textAt(code, find(code, name)));

class Target {
  constructor() { this.listeners = new Map(); }
  addEventListener(type, fn) { (this.listeners.get(type) || this.listeners.set(type, new Set()).get(type)).add(fn); }
  removeEventListener(type, fn) { this.listeners.get(type)?.delete(fn); }
}

const NAMES = ['_deliver', '_awaitInputOpen', '_notOpenYet', '_sendAgain', '_dispatchMouseEvent', '_dispatchWheelEvent',
  '_sendMouseEvent', '_keepOwnEventId', '_disposeDragGestureWatcher', '_watchPopupOpenedByPress', '_dropPopupWatch',
  '_waitForPopupOfPress', '_pressOnArrival', '_endPress', '_watchRollupOfPress', '_pressAckOf',
  '_holdReleaseForItsPress', '_awaitBounded', '_awaitInputHandled', '_whenInputHit', '_ackEndsWait', '_ownerIsPast',
  '_landingVerdict', '_onPageInputEvent', '_handledByTheBrowserWindow'];

// The browser: one clock, one set of timers and one activation chain, as many pages as the test opens.
function browser(code = source) {
  const clock = {t: 1000};
  const sleepers = [];
  const timers = new Set();
  const log = [];
  let ids = 0;
  let chain = Promise.resolve();
  const activateAndRun = fn => { const result = chain.then(() => fn()); chain = result.catch(() => {}); return result; };

  // The clock reaches `t`: the events that sleep for an instant up to it wake, and the turns that follow run.
  const advanceTo = async t => {
    clock.t = t;
    for (const sleeper of sleepers.splice(0)) {
      if (sleeper.at <= t)
        sleeper.wake();
      else
        sleepers.push(sleeper);
    }
    await settle();
  };

  const page = name => {
    const asked = [];
    const painted = new Set();
    const frameLoader = {};
    painted.add(frameLoader);
    const methods = methodsOf(code, NAMES);
    for (const command of ["\\['Page\\.dispatchMouseEvent'\\]", "\\['Page\\.dispatchWheelEvent'\\]"]) {
      assert.ok(find(code, command) >= 0, command + ' is a method of PageHandler');
      methods.push(textAt(code, find(code, command)));
    }
    const make = new Function('EventWatcher', '_stealthfoxHumanize', 'setTimeout', 'clearTimeout', 'dump',
        'tracePageHandler', 'POPUP_SHOWN_WAIT_MS', 'helper', 'PageTarget', 'ChromeUtils',
        'return {\n' + methods.join(',\n') + '\n};');
    class EventWatcher { dispose() {} }
    const h = make(EventWatcher, {enabled: () => false},
        (fn, ms) => { const timer = {fn, ms}; timers.add(timer); return timer; }, timer => { timers.delete(timer); },
        () => {}, () => {}, 1000, {on: () => ({}), removeListeners() {}},
        {Events: {DialogOpened: 'DialogOpened', Crashed: 'Crashed', ContentDetached: 'ContentDetached'}},
        {now: () => clock.t});
    const door = {
      DEFAULT_MOUSE_POINTER_ID: 1,
      WHEEL_EVENT_ASYNC_ENABLED: 1,
      jugglerSendMouseEvent: (type, _browser, x, y, button, clickCount, modifiers, buttons, birth, _beginsDrag, sentAgain) => {
        if (sentAgain)
          log.push({page: name, type: 'again'});
        const id = ++ids;
        log.push({page: name, type, id, birth, at: clock.t, painted: painted.has(frameLoader)});
        return id;
      },
      jugglerSendWheelEvent: (...args) => {
        const [delivered, birth] = args.slice(-2);
        log.push({page: name, type: 'wheel', birth, at: clock.t});
        delivered();
        return false;
      },
    };
    const gate = new StrokeBirth({
      now: () => clock.t,
      sleep: ms => new Promise(wake => { sleepers.push({at: clock.t + ms, wake}); }),
    });
    const pixels = {contains: () => true, browser: {isRemoteBrowser: true}, inBrowser: (x, y) => ({x, y})};
    Object.assign(h, {
      _delivering: Promise.resolve(),
      _inputSent: 0,
      _openDocument: -1,
      _refusedEvents: new Map(),
      _ownEventIds: new Set(),
      _ackedEvents: new Map(),
      _hitWaiters: new Set(),
      _lastHitEventId: 0,
      _lastHitByRoot: new Map(),
      _landingVerdicts: new Map(),
      _chromeHandledEvents: new Set(),
      _pendingEventWatchers: [],
      _pageEventSink: {emit() {}},
      _dragGestureWatcher: null,
      _isDragging: false,
      _popupOfPress: null,
      _popupWatch: null,
      _lastPress: null,
      _rollupPaint: null,
      _paintedFrameLoaders: painted,
      _awaitFirstPaint: async () => { painted.add(frameLoader); },
      _contentPage: {send: async () => ({token: 9})},
      _contentChannel: {
        mainRootId: () => 1,
        endpointFor: () => true,
        sendTo: (root, target, method) => new Promise(answer => { asked.push({root, method, answer}); }),
        armedEntry: () => undefined,
        takeArmed: () => null,
      },
      _pageTarget: {
        _window: {windowUtils: door, document: new Target()},
        activateAndRun,
        _mainActorNumber: 1,
        _linkedBrowser: {frameLoader},
        linkedBrowser: () => ({isRemoteBrowser: true}),
        dialogs: () => [],
      },
      _inputGate: () => gate,
      _pagePixels: async () => pixels,
      _adoptDragSessionIfStarted: async () => {},
      _parentDragSession: () => null,
      _endGesture() {},
      _dragStarted: () => false,
    });
    const mouse = (type, options = {}) => h['Page.dispatchMouseEvent']({
      type, x: 10, y: 20, button: 0, clickCount: 1, modifiers: 0, buttons: type === 'mouseup' ? 0 : 1, latency: 0,
      ...options});
    // The ack of an event, `refused` the context of a document that takes no input when it turned the event away.
    const ack = (id, refused) => h._onPageInputEvent(
        {type: 'mousemove', jugglerEventId: id, pid: 1, refused}, {rootId: 1});
    // The content process answers the oldest question it was asked.
    const answer = async value => {
      assert.ok(asked.length > answered, 'the content process was asked');
      asked[answered++].answer(value);
      await settle();
    };
    let answered = 0;
    return {h, asked, mouse, ack, answer, painted, frameLoader, gate};
  };
  return {clock, log, timers, page, advanceTo, activateAndRun};
}

const sent = log => log.map(e => e.type === 'again' ? 'again' : e.type + (e.id ? '#' + e.id : ''));

// The clock and the timers pass `count` seconds, a turn of one second at a time.
async function seconds(clock, timers, count) {
  for (let i = 0; i < count; i++) {
    clock.t += 1000;
    for (const timer of [...timers]) {
      timers.delete(timer);
      timer.fn();
    }
    await settle(5);
  }
}

test('a page whose document takes no input yet does not hold the input of another page', async () => {
  const {log, page} = browser();
  const a = page('A');
  const b = page('B');
  b.h._openDocument = 1;
  const first = a.mouse('mousemove');
  await settle();
  const second = b.mouse('mousemove');
  await settle();
  assert.deepEqual(log.map(e => e.page), ['B'], 'B goes while A waits: ' + JSON.stringify(log));
  b.ack(log[0].id);
  await second;
  await a.answer({open: true, waited: true});
  assert.deepEqual(log.map(e => e.page), ['B', 'A']);
  a.ack(log[1].id);
  await first;
});

test('negative control: with the wait inside the activation, the page that waits holds every page', async () => {
  const old = source.replace('return {closed: this._contentChannel.mainRootId(), paint: true};',
      'await this._awaitInputOpen(this._contentChannel.mainRootId());');
  assert.notEqual(old, source, 'the line the control replaces is in the handler');
  const {log, page} = browser(old);
  const a = page('A');
  const b = page('B');
  b.h._openDocument = 1;
  a.mouse('mousemove');
  await settle();
  b.mouse('mousemove');
  await settle();
  assert.deepEqual(log, [], 'B is stuck behind A in the chain: ' + JSON.stringify(log));
});

test('a stroke that waited moves as a whole: no birth before the instant the parent learned, the distances of the plan', async () => {
  const {log, page, advanceTo} = browser();
  const a = page('A');
  const all = [0, 80, 160].map(at => a.mouse('mousemove', {stroke: 's', at}));
  await settle();
  await advanceTo(1080);
  await advanceTo(1160);
  assert.deepEqual(log, [], 'nothing is sent to a document that takes no input');
  await advanceTo(1500);
  await a.answer({open: true, waited: true});
  await advanceTo(1580);
  await advanceTo(1660);
  assert.deepEqual(log.map(e => e.birth), [1500, 1580, 1660], 'born from the instant it was learned open, 80 ms apart');
  assert.deepEqual(log.map(e => e.at), [1500, 1580, 1660], 'and handed over then, not before their birth');
  for (const e of log)
    a.ack(e.id);
  await Promise.all(all);
  assert.equal(a.asked.length, 1, 'one question for the document: the answer is kept');
});

test('a command with a latency and no stroke is not born before the wait ended either', async () => {
  const {log, page, advanceTo} = browser();
  const a = page('A');
  const move = a.mouse('mousemove', {latency: 16});
  await settle();
  await advanceTo(1500);
  await a.answer({open: true, waited: true});
  assert.deepEqual(log, [], 'its birth would be before the instant the document was learned open');
  await advanceTo(1516);
  assert.deepEqual(log.map(e => [e.birth, e.at]), [[1500, 1516]]);
  a.ack(log[0].id);
  await move;
});

for (const twice of [false, true]) {
  test('an event a document turned away is sent once more when it takes input' +
       (twice ? ', and not a third time when it is turned away again' : ''), async () => {
    const {log, page} = browser();
    const a = page('A');
    a.h._openDocument = 1;
    const move = a.mouse('mousemove');
    await settle();
    a.ack(1, 7);
    await settle();
    assert.deepEqual(sent(log), ['mousemove#1'], 'not sent again before the document that turned it away takes input');
    assert.equal(a.asked[0].root, 7, 'the process that turned it away is the one asked');
    await a.answer({open: true, waited: true});
    assert.deepEqual(sent(log), ['mousemove#1', 'again', 'mousemove#2']);
    a.ack(2, twice ? 7 : undefined);
    assert.deepEqual(await move, {});
    assert.deepEqual(sent(log), ['mousemove#1', 'again', 'mousemove#2']);
  });
}

test('not sent again when something newer of the page has gone: the older move is lost, as the move of a person is', async () => {
  const {log, page} = browser();
  const a = page('A');
  a.h._openDocument = 1;
  const older = a.mouse('mousemove');
  await settle();
  const newer = a.mouse('mousemove');
  await settle();
  a.ack(1, 7);
  a.ack(2);
  await Promise.all([older, newer]);
  assert.deepEqual(sent(log), ['mousemove#1', 'mousemove#2']);
  assert.equal(a.asked.length, 0, 'the older command ends as today, without waiting');
});

test('the release of a press that was turned away goes after the press sent again has been handled', async () => {
  const {log, page} = browser();
  const a = page('A');
  a.h._openDocument = 1;
  const press = a.mouse('mousedown');
  const release = a.mouse('mouseup');
  await settle();
  a.ack(1, 7);
  await settle();
  await a.answer({open: true, waited: true});
  assert.deepEqual(sent(log), ['mousedown#1', 'again', 'mousedown#2'], 'the release is held behind the press');
  a.ack(2);
  await settle();
  assert.deepEqual(sent(log), ['mousedown#1', 'again', 'mousedown#2', 'mouseup#3']);
  a.ack(3);
  await Promise.all([press, release]);
});

test('a turn that finds its document closed, a tab that was behind, leaves the chain, waits and goes in again', async () => {
  const {page, activateAndRun} = browser();
  const a = page('A');
  const order = [];
  let closed = true;
  const ticket = a.gate.enter({});
  ticket.release();
  const first = a.h._deliver(ticket, () => activateAndRun(async () => {
    if (closed)
      return {closed: 1};
    order.push('A');
  }));
  await settle();
  await activateAndRun(async () => { order.push('B'); });
  assert.deepEqual(order, ['B'], 'the chain of every page is free while A waits');
  closed = false;
  await a.answer({open: true, waited: true});
  await first;
  assert.deepEqual(order, ['B', 'A']);
  assert.equal(ticket.sentAt, 1, 'what went has its place among the inputs of the page');
});

test('a new document, or one that came back from the cache, is asked again', async () => {
  const {log, page} = browser();
  const a = page('A');
  const move = async () => {
    const before = log.length;
    const command = a.mouse('mousemove');
    await settle();
    if (a.asked.length > questions) {
      questions++;
      await a.answer({open: true, waited: false});
    }
    assert.equal(log.length, before + 1, 'the move went');
    a.ack(log[before].id);
    await command;
  };
  let questions = 0;
  await move();
  await move();
  assert.equal(a.asked.length, 1, 'the document is known to take input');
  a.h._pageTarget._mainActorNumber = 2;
  await move();
  assert.equal(a.asked.length, 2, 'the actor of the top changed: ask again');
  // What changes that number: the target takes the actor of a new document, and of one restored from the cache.
  const registry = read('TargetRegistry.js');
  assert.match(registry, /if \(isMain\)\s+this\._mainActorNumber = this\._actorSequenceNumber;/);
  assert.match(registry, /onActorCreated\(actor, browserId, rootId\) \{[\s\S]{0,300}\.setActor\(actor, rootId\);/);
});

test('a wheel for a document that takes no input yet is sent once, after it does, and a 0 px answer ends it', async () => {
  const {log, page} = browser();
  const a = page('A');
  const wheel = a.h['Page.dispatchWheelEvent']({x: 10, y: 20, notchX: 0, notchY: 1, modifiers: 0, latency: 0});
  await settle();
  assert.deepEqual(log, []);
  await a.answer({open: true, waited: true});
  assert.deepEqual(sent(log), ['wheel']);
  // What the process of the event answers for a notch it did not scroll (StealthJugglerAck.h, AckWheelPixels).
  a.h._onPageInputEvent({type: 'wheel', pixels: 0}, {rootId: 1});
  assert.deepEqual(await wheel, {pixels: 0});
});

test('a document that never takes input: the command fails and says what it waited for, and nothing is sent', async () => {
  const {clock, log, timers, page} = browser();
  const a = page('A');
  const move = a.mouse('mousemove');
  const failed = assert.rejects(move,
      /did not handle an input \(its document takes none from a user yet\) within 30 s/);
  await settle();
  for (let i = 0; i < 40 && timers.size; i++) {
    const [timer] = timers;
    timers.delete(timer);
    clock.t += 1000;
    timer.fn();
    await settle(5);
  }
  await failed;
  assert.deepEqual(log, []);
});

test('a document that opens and closes without end stops at the same bound', async () => {
  const {clock, page} = browser();
  const a = page('A');
  const ticket = a.gate.enter({});
  ticket.release();
  const failed = assert.rejects(a.h._deliver(ticket, async () => ({closed: 1})),
      /the page took no input of a user within 30 s/);
  await settle();
  for (let i = 0; i < 5; i++) {
    clock.t += 10000;
    if (a.asked[i])
      await a.answer({open: true, waited: true});
  }
  await failed;
});

test('the release of a press sent again waits for its ack even when the document takes input after 8 s', async () => {
  const {clock, log, timers, page} = browser();
  const a = page('A');
  a.h._openDocument = 1;
  const press = a.mouse('mousedown');
  const release = a.mouse('mouseup');
  await settle();
  a.ack(1, 7);
  await settle();
  await seconds(clock, timers, 8);
  assert.deepEqual(sent(log), ['mousedown#1'], 'nothing goes while the document takes no input');
  await a.answer({open: true, waited: true});
  assert.deepEqual(sent(log), ['mousedown#1', 'again', 'mousedown#2']);
  a.ack(2);
  await settle();
  a.ack(3);
  await Promise.all([press, release]);
  assert.deepEqual(sent(log), ['mousedown#1', 'again', 'mousedown#2', 'mouseup#3']);
});

// A press held at the gate has not gone: the 5 s of its release do not run on it.
for (const code of [source, source.replace('await press.sent;', '')]) {
  const control = code !== source;
  test((control ? 'negative control: without the wait for the press to go, its release does not wait for its ack'
      : 'the release of a press held 8 s for its document goes only after the press has been handled'), async () => {
    const {clock, log, timers, page} = browser(code);
    const a = page('A');
    const press = a.mouse('mousedown');
    const release = a.mouse('mouseup');
    await settle();
    await seconds(clock, timers, 8);
    assert.deepEqual(log, []);
    await a.answer({open: true, waited: true});
    assert.deepEqual(sent(log), control ? ['mousedown#1', 'mouseup#2'] : ['mousedown#1']);
    a.ack(1);
    await settle();
    a.ack(2);
    await Promise.all([press, release]);
    assert.deepEqual(sent(log), ['mousedown#1', 'mouseup#2']);
  });
}

test('two pages in two windows: neither waits for the paint of the other', async () => {
  const {log, page} = browser();
  const [a, b] = ['A', 'B'].map(name => {
    const one = page(name);
    one.h._openDocument = 1;
    one.painted.delete(one.frameLoader);
    one.h._awaitFirstPaint = () => one.painted.has(one.frameLoader) ? Promise.resolve() : new Promise(resolve => {
      one.paint = () => { one.painted.add(one.frameLoader); resolve(); };
    });
    return one;
  });
  const first = a.mouse('mousemove');
  const second = b.mouse('mousemove');
  await settle();
  assert.deepEqual(log, []);
  b.paint();
  await settle();
  assert.deepEqual(log.map(e => [e.page, e.painted]), [['B', true]], 'B goes while A has not painted');
  b.ack(log[0].id);
  await second;
  a.paint();
  await settle();
  assert.deepEqual(log.map(e => [e.page, e.painted]), [['B', true], ['A', true]]);
  a.ack(log[1].id);
  await first;
});

// Two tabs of one window: only the one in front paints, and the activation brings its tab to the front. A tab behind
// says at once that it has not painted (PageAgent._firstPaint); a paint comes, at the next frame, to the tab that is
// still in front.
for (const control of [false, true]) {
  test((control ? 'negative control: with every wait outside the activation, a gesture goes before its document painted'
      : 'two tabs of one window: no gesture goes before its own document has painted'), async () => {
    const code = !control ? source : source.replace('(!waits && !this._paintedFrameLoaders', '(waits < 2 && !this._paintedFrameLoaders')
        .replace(/^ +await this\._awaitFirstPaint\(\);\r?\n(?= +\/\/ The popups)/m, '');
    const {log, page, activateAndRun} = browser(code);
    let front;
    const frames = [];
    const [a, b] = ['A', 'B'].map(name => {
      const one = page(name);
      one.h._openDocument = 1;
      one.painted.delete(one.frameLoader);
      one.h._pageTarget.activateAndRun = fn => activateAndRun(() => { front = name; return fn(); });
      one.h._awaitFirstPaint = async () => {
        if (one.painted.has(one.frameLoader) || front !== name)
          return;
        await new Promise(resolve => frames.push(resolve));
        if (front === name)
          one.painted.add(one.frameLoader);
      };
      return one;
    });
    const commands = [a.mouse('mousemove'), b.mouse('mousemove')];
    await settle();
    for (let i = 0; i < 8; i++) {
      for (const frame of frames.splice(0))
        frame();
      await settle();
    }
    assert.equal(log.length, 2, 'both went: ' + JSON.stringify(log));
    assert.equal(log.every(e => e.painted), !control, JSON.stringify(log));
    for (const e of log)
      (e.page === 'A' ? a : b).ack(e.id);
    await Promise.all(commands);
  });
}

// What the client reads of a bare reply to a command with a landing is a click that was made (core actions.py).
for (const why of ['turned away again', 'something newer has gone']) {
  test('a command that asked where it landed and is let go says so: ' + why, async () => {
    const {page} = browser();
    const a = page('A');
    a.h._openDocument = 1;
    const move = a.mouse('mousemove', {landsOn: {}});
    await settle();
    let newer;
    if (why === 'something newer has gone') {
      newer = a.mouse('mousemove');
      await settle();
      a.ack(1, 7);
      a.ack(2);
    } else {
      a.ack(1, 7);
      await settle();
      await a.answer({open: true, waited: true});
      a.ack(2, 7);
    }
    assert.deepEqual(await move,
        {landing: {type: 'mousemove', landed: false, seen: 0, on: 'a document that takes no input of a user yet'}});
    await newer;
  });
}

test('the content process asks Firefox in the task that sends, and names the context of a document that takes none', async () => {
  const agentSource = read('content/PageAgent.js');
  const make = new Function('return {\n' + methodsOf(agentSource, ['_takesNoUserInput', '_awaitUserInput']).join(',\n') + '\n};');
  const agent = make();
  let opening = null;
  let modal = false;
  const utils = {jugglerUserInputOpening: () => opening, isInModalState: () => modal};
  const win = {windowUtils: utils, browsingContext: {id: 42}};
  const frame = {domWindow: () => win};
  agent._frameTree = {mainFrame: () => frame};

  assert.equal(agent._takesNoUserInput(frame), 0, 'no promise: Firefox takes input');
  assert.deepEqual(await agent._awaitUserInput(), {open: true, waited: false});
  let open;
  opening = new Promise(resolve => { open = resolve; });
  assert.equal(agent._takesNoUserInput(frame), 42);
  const waiting = agent._awaitUserInput();
  open(true);
  assert.deepEqual(await waiting, {open: true, waited: true});
  modal = true;
  assert.equal(agent._takesNoUserInput(frame), 0, 'a page under a dialog is left to the dialog');
});

test('the gate is on before the first content process, and the question and its number are wired', () => {
  const juggler = read('components/Juggler.js');
  const pref = juggler.indexOf("getDefaultBranch('').setBoolPref('dom.input_events.security.isUserInputHandlingDelayTest', true)");
  assert.ok(pref >= 0 && pref < juggler.indexOf('registerFrameActors();'), 'declared before any actor is registered');
  assert.match(read('ContentMux.js'), /^\s*awaitUserInput: toMain,/m);
});
