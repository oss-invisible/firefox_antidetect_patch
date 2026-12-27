// The tap (juggler/nettap/) observes the requests of a page only as far as the client listens: the events for a request, a
// response, the end or the failure of a request, or a wait for the network idle; the bodies for the first three. With
// neither, nothing of the network is observed beyond the callbacks of an authentication, so a page pays for no observation
// nobody asked for. A request listened for only after it left is told then, as past, and a body nobody listened for when
// it arrived is answered with an error that says so, never with a part of it. NetworkObserver says the level to the tap;
// the commands reach it through TargetRegistry's PageTarget.updateListenedEvents.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { buildWorld, fakeNetTap } from './_engine.mjs';
import { settle } from './_turns.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');

// A tap that writes down the levels it is told and the past requests asked of it, and answers `quietMs`.
function world() {
  const tap = { levels: [], past: [], bodies: [], quietMs: 0 };
  const w = buildWorld({ tap: obs => Object.assign(fakeNetTap(obs), {
    setPageLevel: (browserId, events, bodies) => {
      tap.levels.push([browserId, events, bodies]);
      return tap.quietMs;
    },
    takePastRequests: browserId => tap.past.push(browserId),
    takeFinishedBodies: () => tap.bodies.splice(0),
  }) });
  return { ...w, tap };
}

// The handler class of `file` alone, so that a command runs as it does in the product.
function handlerOf(file, name) {
  const anything = new Proxy(function () {}, { get: () => class {} });
  const scope = { ChromeUtils: { importESModule: () => anything }, Components: { interfaces: {}, classes: {}, results: {} }, Services: {}, dump: () => {} };
  vm.createContext(scope);
  vm.runInContext(fs.readFileSync(path.join(ROOT, 'protocol', file), 'utf8').replace(/^export /gm, '') +
      `\n;globalThis.__handler = ${name};`, scope);
  return Object.create(scope.__handler.prototype);
}

// A page of `context` with its session, as the PageHandler of a page attaches it.
async function attachedPage({ engine, registry, PageNetwork }, context) {
  const window = await engine.openWindow();
  const tab = window.gBrowser.openTab(context.userContextId, browser => {
    const content = engine.newContent(browser.browsingContext, 'page');
    registry.onActorCreated(content.actor, browser.browsingContext.browserId, browser.browsingContext.id);
  });
  const browserId = tab.linkedBrowser.browsingContext.browserId;
  const target = registry.targetForBrowserId(browserId);
  await settle();
  const pageNetwork = PageNetwork.forPageTarget(target);
  pageNetwork.attachSession({ sessionId: () => 'session-' + browserId });
  return { target, browserId, pageNetwork };
}

// The page's commands, on the handler of the product.
function commandsOf(page) {
  const handler = handlerOf('PageHandler.js', 'PageHandler');
  handler._pageTarget = page.target;
  handler._pageNetwork = page.pageNetwork;
  return handler;
}

test('the level the tap is told follows what the page and its context listen to, events and bodies apart', async () => {
  const w = world();
  const context = w.registry.createBrowserContext(false);
  const page = await attachedPage(w, context);
  const level = () => w.tap.levels.at(-1).slice(1);
  assert.deepEqual(level(), [false, false], 'nothing is observed for a client that listens to nothing');
  const commands = commandsOf(page);

  for (const [events, expected] of [
    [['console', 'dialog'], [false, false]],
    [['requestFailed'], [true, false]],
    [['networkIdle'], [true, false]],
    [['request'], [true, true]],
    [['response'], [true, true]],
    [['requestFinished'], [true, true]],
    [[], [false, false]],
  ]) {
    await commands['Page.setListenedEvents']({ events });
    assert.deepEqual(level(), expected, events.join());
    assert.equal(w.tap.levels.at(-1)[0], page.browserId);
  }

  const browser = handlerOf('BrowserHandler.js', 'BrowserHandler');
  browser._targetRegistry = { browserContextForId: () => context };
  await browser['Browser.setListenedEvents']({ browserContextId: 'c', events: ['response'] });
  assert.deepEqual(level(), [true, true], 'the listener of the context counts for its pages');
  await commands['Page.setListenedEvents']({ events: [] });
  assert.deepEqual(level(), [true, true], 'a page that listens to nothing keeps what its context listens to');
});

test('a popup of a context that listens has its level when its session is attached, before the client can speak', async () => {
  const w = world();
  const context = w.registry.createBrowserContext(false);
  await context.setListenedEvents(['requestFailed']);
  const popup = await attachedPage(w, context);
  assert.deepEqual(w.tap.levels, [[popup.browserId, true, false]]);
});

test('the command of a page answers the quiet the tap knows of, and the past requests are asked of the tap', async () => {
  const w = world();
  const page = await attachedPage(w, w.registry.createBrowserContext(false));
  const commands = commandsOf(page);
  w.tap.quietMs = 640;
  assert.deepEqual({ ...await commands['Page.setListenedEvents']({ events: ['networkIdle'] }) }, { quietMs: 640 });
  await commands['Page.takePastRequests']({});
  assert.deepEqual(w.tap.past, [page.browserId]);
});

test('a body nothing listened for is answered with an error that says why, not with a part of it', async () => {
  const w = world();
  const page = await attachedPage(w, w.registry.createBrowserContext(false));
  w.tap.bodies.push({ requestId: '9', notKept: true, size: 512 });
  await assert.rejects(() => page.pageNetwork.getResponseBody('9'), /was not kept: nothing listened for its response/);
});
