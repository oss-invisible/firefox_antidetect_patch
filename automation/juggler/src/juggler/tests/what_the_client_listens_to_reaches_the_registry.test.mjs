// What the client listens to reaches the engine as one signal: Browser.setListenedEvents for a context, Page.setListenedEvents
// for a page, and TargetRegistry's PageTarget.listens(name) for whoever observes something only for the client. A popup has
// the events of its context from birth. This test loads the product files as the other tests of this folder do (_engine.mjs).

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { buildWorld } from './_engine.mjs';
import { settle } from './_turns.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');

// The handler class of `file` alone, so that a command runs as it does in the product.
function handlerOf(file, name) {
  const anything = new Proxy(function () {}, { get: () => class {} });
  // What the file reads at load, none of which a command of this test reaches.
  const scope = { ChromeUtils: { importESModule: () => anything }, Components: { interfaces: {}, classes: {}, results: {} }, Services: {}, dump: () => {} };
  vm.createContext(scope);
  vm.runInContext(fs.readFileSync(path.join(ROOT, 'protocol', file), 'utf8').replace(/^export /gm, '') +
      `\n;globalThis.__handler = ${name};`, scope);
  return Object.create(scope.__handler.prototype);
}

async function openPage({ engine, registry }, context) {
  const window = await engine.openWindow();
  const tab = window.gBrowser.openTab(context.userContextId, browser => {
    const content = engine.newContent(browser.browsingContext, 'page');
    registry.onActorCreated(content.actor, browser.browsingContext.browserId, browser.browsingContext.id);
  });
  const target = registry.targetForBrowserId(tab.linkedBrowser.browsingContext.browserId);
  await settle();
  return target;
}

test('a page listens to what was said for it and for its context, and a later page of the context from birth', async () => {
  const w = buildWorld();
  const context = w.registry.createBrowserContext(false);
  const first = await openPage(w, context);
  assert.equal(first.listens('request'), false, 'nothing is observed for the client until it listens');

  const browser = handlerOf('BrowserHandler.js', 'BrowserHandler');
  browser._targetRegistry = { browserContextForId: () => context };
  const page = handlerOf('PageHandler.js', 'PageHandler');
  page._pageTarget = first;

  await browser['Browser.setListenedEvents']({ browserContextId: 'c', events: ['response'] });
  await page['Page.setListenedEvents']({ events: ['console'] });
  assert.deepEqual(['request', 'response', 'console'].map(name => first.listens(name)), [false, true, true]);

  // A page that opens now, as a popup does, asks before the client has said anything about it.
  const second = await openPage(w, context);
  assert.deepEqual(['response', 'console'].map(name => second.listens(name)), [true, false]);

  // Each command gives the whole set: what is not in it any more is no longer listened to.
  await page['Page.setListenedEvents']({ events: [] });
  await browser['Browser.setListenedEvents']({ browserContextId: 'c', events: ['request'] });
  assert.deepEqual(['request', 'response', 'console'].map(name => first.listens(name)), [true, false, false]);
});

test('the command of a context is answered when every page of it has taken the change', async () => {
  const w = buildWorld();
  const context = w.registry.createBrowserContext(false);
  const target = await openPage(w, context);
  let taken;
  target.updateListenedEvents = () => new Promise(resolve => taken = resolve);
  let answered = false;
  const reply = context.setListenedEvents(['worker']).then(() => answered = true);
  await settle();
  assert.equal(answered, false);
  taken();
  await reply;
  assert.equal(answered, true);
});
