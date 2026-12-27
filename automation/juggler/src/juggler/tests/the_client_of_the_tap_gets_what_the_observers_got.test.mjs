// The tap (juggler/nettap/nsJugglerNetTap.cpp) writes the network of a page on the pipe itself. JavaScript keeps the
// channels of its own road, and what the tap cannot do alone it asks of its client (nsIJugglerNetTapClient). NetworkObserver
// is that client, and tells the tap what the tap cannot read: the roads, the extra headers, the sessions, the channels it
// owns. A wrong answer here breaks the product: a request of a route that no event follows, a header the server of the site
// does not get, a 401 answered without the tap being told of the retry, a body nobody can read.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { buildWorld } from './_engine.mjs';
import { settle, until } from './_turns.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');

// What is made inside the vm of the product has the prototypes of that realm: compared as the plain data it is.
const plain = value => JSON.parse(JSON.stringify(value));

// A tap that writes down what it is told and keeps its client for the test. It registers no observer of necko: the test
// calls the client, as nsJugglerNetTap.cpp does.
function recordingTap() {
  const tap = { calls: [], client: null, bodies: [], detached: false, quietMs: 0 };
  const say = name => (...args) => { tap.calls.push([name, ...args]); };
  Object.assign(tap, {
    start(client, ...args) {
      tap.client = client;
      tap.calls.push(['start', ...args]);
    },
    stop: say('stop'),
    attachSession: say('attachSession'),
    detachSession: browserId => {
      tap.calls.push(['detachSession', browserId]);
      return tap.detached;
    },
    setFrameGate: say('setFrameGate'),
    sendRecord: say('sendRecord'),
    setPageRoad: say('setPageRoad'),
    setContextRoad: say('setContextRoad'),
    setExtraHeaders: say('setExtraHeaders'),
    own: say('own'),
    disown: say('disown'),
    expectAuthRetry: say('expectAuthRetry'),
    setPageLevel: (...args) => {
      tap.calls.push(['setPageLevel', ...args]);
      return tap.quietMs;
    },
    takePastRequests: say('takePastRequests'),
    takeFinishedBodies: browserId => {
      tap.calls.push(['takeFinishedBodies', browserId]);
      return tap.bodies.splice(0);
    },
  });
  tap.of = name => tap.calls.filter(call => call[0] === name).map(call => call.slice(1));
  return tap;
}

function world() {
  const tap = recordingTap();
  return { ...buildWorld({ tap: () => tap }), tap };
}

async function newPage({ engine, registry, PageNetwork }, context = registry.createBrowserContext(false)) {
  const window = await engine.openWindow();
  const tab = window.gBrowser.openTab(context.userContextId, browser => {
    const content = engine.newContent(browser.browsingContext, 'page');
    registry.onActorCreated(content.actor, browser.browsingContext.browserId, browser.browsingContext.id);
  });
  const browsingContext = tab.linkedBrowser.browsingContext;
  const target = registry.targetForBrowserId(browsingContext.browserId);
  await settle();
  return { context, target, browsingContext, browserId: browsingContext.browserId, pageNetwork: PageNetwork.forPageTarget(target) };
}

// A channel of `page`, or of no page when `page` is null, and what was set on its request headers.
function channelOf({ engine }, page, url = 'https://site.test/a') {
  const channel = engine.newChannel({
    url,
    browsingContext: page ? page.browsingContext : { browserId: 999999 },
    userContextId: page ? page.context.userContextId : 0,
    listener: { onStartRequest() {}, onDataAvailable() {}, onStopRequest() {} },
  });
  channel.headersSet = [];
  channel.setRequestHeader = (name, value) => channel.headersSet.push([name, value]);
  Object.assign(channel.URI, { scheme: 'https', hostPort: new URL(url).hostname });
  return channel;
}

// The events of the network of `page`, in order, as [name, payload, frameId].
function eventsOf({ PageNetwork }, page) {
  const events = [];
  for (const name of Object.values(PageNetwork.Events))
    page.pageNetwork.on(name, (event, payload, frameId) => events.push([event, payload, frameId]));
  return events;
}

test('the tap starts with the names it writes and no file of its shadow, and JavaScript observes and collects nothing', () => {
  const { tap, engine, Services } = world();
  const starts = tap.of('start');
  assert.equal(starts.length, 1);
  const [contentTypes, tlsVersions, shadowFile] = starts[0];
  assert.ok(contentTypes.length > 0 && tlsVersions.length > 0);
  assert.equal(shadowFile, '');
  const observed = [...Services.obs.topics]
      .filter(([topic, list]) => /^(http-on-|service-worker-synthesized)/.test(topic) && list.length)
      .map(([topic]) => topic);
  assert.deepEqual(observed, [], 'every channel of the browser would run JavaScript there');
  assert.equal(engine.collectors.size, 0, 'every redirect of the browser would run JavaScript there');
});

test('the client is told of a request, of the answer of a service worker and of a response as the observers were', async () => {
  const w = world();
  const page = await newPage(w);
  const events = eventsOf(w, page);
  const channel = channelOf(w, page);
  w.tap.client.onRequest(channel);
  w.engine.offerToInterceptController(channel);
  w.tap.client.onServiceWorkerResponse(channel);
  w.tap.client.onResponse(channel, true);
  assert.deepEqual(events.map(event => event[0]), [w.PageNetwork.Events.Request, w.PageNetwork.Events.Response]);
  assert.equal(events[0][1].url, 'https://site.test/a');
  assert.equal(events[1][1].requestId, events[0][1].requestId);
  assert.equal(events[1][1].fromCache, true);
  assert.equal(events[1][1].fromServiceWorker, true);
});

test('a redirect the client is told of joins the request that follows to the one it follows', async () => {
  const w = world();
  const page = await newPage(w);
  const events = eventsOf(w, page);
  const first = channelOf(w, page);
  w.tap.client.onRequest(first);
  w.engine.offerToInterceptController(first);
  const second = channelOf(w, page, 'https://site.test/b');
  w.tap.client.onRedirect(first, second, 1 /* REDIRECT_TEMPORARY */);
  w.tap.client.onRequest(second);
  w.engine.offerToInterceptController(second);
  const requests = events.filter(event => event[0] === w.PageNetwork.Events.Request).map(event => event[1]);
  assert.equal(requests.length, 2);
  assert.equal(requests[1].redirectedFrom, requests[0].requestId);
});

test('a channel of JavaScript is owned by it until its request ends', async () => {
  const w = world();
  const page = await newPage(w);
  const channel = channelOf(w, page);
  w.tap.client.onRequest(channel);
  w.engine.offerToInterceptController(channel);
  assert.deepEqual(w.tap.of('own').map(call => call[0] === channel), [true]);
  assert.deepEqual(w.tap.of('disown'), []);
  channel.listener.onStartRequest(channel);
  channel.listener.onStopRequest(channel, 0);
  await settle();
  assert.ok(w.tap.of('disown').some(call => call[0] === channel));
});

test('the tap is told the extra headers of a page, flat, when the page is made and at each change of its context, with the road', async () => {
  const w = world();
  const context = w.registry.createBrowserContext(false);
  context.extraHTTPHeaders = [{ name: 'X-A', value: '1' }];
  const page = await newPage(w, context);
  assert.deepEqual(plain(w.tap.of('setExtraHeaders').at(-1)), [page.browserId, ['X-A', '1']]);
  context.extraHTTPHeaders = [{ name: 'X-B', value: '2' }, { name: 'X-C', value: '3' }];
  w.netTapContextChanged(context);
  assert.deepEqual(plain(w.tap.of('setExtraHeaders').at(-1)), [page.browserId, ['X-B', '2', 'X-C', '3']]);
  assert.deepEqual(w.tap.of('setContextRoad').at(-1), [context.userContextId, false]);
  context.requestInterceptionEnabled = true;
  w.netTapContextChanged(context);
  assert.deepEqual(w.tap.of('setContextRoad').at(-1), [context.userContextId, true]);
  context.requestInterceptionEnabled = false;
  context.serviceWorkersBlocked = true;
  w.netTapContextChanged(context);
  assert.deepEqual(w.tap.of('setContextRoad').at(-1), [context.userContextId, true]);
  context.serviceWorkersBlocked = false;
  page.pageNetwork.setExtraHTTPHeaders([{ name: 'X-P', value: '4' }]);
  assert.deepEqual(plain(w.tap.of('setExtraHeaders').at(-1)), [page.browserId, ['X-B', '2', 'X-C', '3', 'X-P', '4']]);
});

test('a page with interception takes the road of JavaScript, and leaves it', async () => {
  const w = world();
  const page = await newPage(w);
  page.pageNetwork.enableRequestInterception();
  assert.deepEqual(w.tap.of('setPageRoad').at(-1), [page.browserId, true]);
  page.pageNetwork.disableRequestInterception();
  assert.deepEqual(w.tap.of('setPageRoad').at(-1), [page.browserId, false]);
});

test('a route put while a request was on its way takes the channel over, with the headers the tap put on it once', async () => {
  const w = world();
  const context = w.registry.createBrowserContext(false);
  context.extraHTTPHeaders = [{ name: 'X-A', value: '1' }];
  const page = await newPage(w, context);
  const events = eventsOf(w, page);
  page.pageNetwork.enableRequestInterception();
  const channel = channelOf(w, page);
  assert.equal(w.tap.client.takeForInterception(channel.URI, channel), true, 'the channel is to be intercepted');
  assert.deepEqual(w.tap.of('own').map(call => call[0] === channel), [true]);
  assert.deepEqual(channel.headersSet, [], 'the tap set them, a second time would repeat them');
  assert.deepEqual(events, [], 'the request is said when the route has it');

  page.pageNetwork.disableRequestInterception();
  const other = channelOf(w, page, 'https://site.test/b');
  assert.equal(w.tap.client.takeForInterception(other.URI, other), false);
  assert.deepEqual(events.map(event => event[0]), [w.PageNetwork.Events.Request]);

  // The control: a channel that comes by http-on-modify-request gets them from JavaScript.
  const plainRoad = channelOf(w, page, 'https://site.test/c');
  w.tap.client.onRequest(plainRoad);
  assert.deepEqual(plainRoad.headersSet, [['X-A', '1']]);
});

test('a challenge of a channel of the tap is answered as one of JavaScript, and the tap is told of the retry', async () => {
  const w = world();
  const page = await newPage(w);
  page.context.httpCredentials = { username: 'u', password: 'p' };
  const channel = channelOf(w, page);
  const authInfo = { flags: 0 };
  assert.equal(w.tap.client.authPrompt(channel, null).promptAuth(channel, 0, authInfo), true);
  assert.deepEqual([authInfo.username, authInfo.password], ['u', 'p']);
  assert.deepEqual(w.tap.of('expectAuthRetry').map(call => call[0] === channel), [true]);

  const again = { flags: w.Ci.nsIAuthInformation.PREVIOUS_FAILED };
  assert.equal(w.tap.client.authPrompt(channel, null).promptAuth(channel, 0, again), false);
  assert.equal(w.tap.of('expectAuthRetry').length, 1, 'no retry is coming');

  const noPage = channelOf(w, null);
  assert.equal(w.tap.client.authPrompt(noPage, null), null, 'nobody offers a window: the 401 stays the answer');
  const offers = { getInterface: iid => {
    if (iid === w.Ci.nsIAuthPrompt2)
      return {};
    throw new Error('no interface');
  } };
  assert.equal(w.tap.client.authPrompt(noPage, offers).promptAuth(noPage, 0, { flags: 0 }), false);
});

test('the bodies the tap finished are in the store of the page, read from their copies, in a task after their end', async () => {
  const w = world();
  const page = await newPage(w);
  page.pageNetwork.attachSession({ sessionId: () => 'session-1' });
  const directory = page.pageNetwork._bodiesDirectory();
  assert.deepEqual(plain(w.tap.of('attachSession').at(-1)).slice(0, 3), [page.browserId, 'session-1', directory]);

  // A copy as the tap leaves it: every byte given to it, and finished.
  const body = async (requestId, bytes) => {
    const file = w.io.PathUtils.join(directory, 'tap-' + requestId);
    const copy = w.bodyTee.open(file, { onDataAvailable() {} });
    copy.listener.onDataAvailable(null, { data: bytes }, 0, bytes.length);
    await copy.finish();
    return { requestId, directory, path: file, copy, size: bytes.length, contentEncoding: '', lost: false };
  };

  w.tap.bodies.push(await body('71', 'abc'));
  const taken = w.tap.of('takeFinishedBodies').length;
  w.tap.client.bodiesReady(page.browserId);
  assert.equal(w.tap.of('takeFinishedBodies').length, taken, 'the tap is in the middle of the end of a request');
  await settle();
  assert.equal(w.tap.of('takeFinishedBodies').length, taken + 1);
  assert.equal((await page.pageNetwork.getResponseBody('71')).base64body, btoa('abc'));

  // A body that waits is taken by the question for it, without waiting for that task.
  w.tap.bodies.push(await body('72', 'defg'));
  assert.equal((await page.pageNetwork.getResponseBody('72')).base64body, btoa('defg'));
});

test('a record of a closed frame goes into the events of its name, whole, and a gate opened before the session is not said', async () => {
  const w = world();
  const page = await newPage(w);
  const events = eventsOf(w, page);
  page.pageNetwork.setFrameGate('subframe-2', true);
  assert.deepEqual(w.tap.of('setFrameGate'), []);
  page.pageNetwork.attachSession({ sessionId: () => 'session-1' });
  page.pageNetwork.setFrameGate('subframe-2', true);
  assert.deepEqual(w.tap.of('setFrameGate'), [[page.browserId, 'subframe-2', true]]);

  const record = { name: 'Network.requestFailed', requestId: '5', frameId: '' };
  w.tap.client.onHeldRecord(page.browserId, record);
  assert.equal(events.length, 1);
  assert.equal(events[0][0], w.PageNetwork.Events.RequestFailed);
  assert.equal(events[0][1].tapRecord, record);
  assert.equal(events[0][1].requestId, '5');
  assert.equal(events[0][2], undefined, 'a record with no frame says no frame');
  page.pageNetwork.sendRecord(record);
  assert.equal(w.tap.of('sendRecord')[0][0], record);
});

test('a page that goes is told to the tap, and the folder of its bodies goes with what the tap had written there', async () => {
  const w = world();
  w.tap.detached = true;
  const page = await newPage(w);
  const directory = page.pageNetwork._bodiesDirectory();
  await w.io.IOUtils.makeDirectory(directory, { createAncestors: true, ignoreExisting: true });
  await w.io.IOUtils.write(w.io.PathUtils.join(directory, 'tap-9'), new Uint8Array([1]), {});
  page.target.close();
  // The removal is work of the disk: waited for by its effect, not by a number of turns.
  await until('the folder of the page is gone', () => !fs.existsSync(directory));
  assert.deepEqual(w.tap.of('detachSession'), [[page.browserId]]);
});

test('every call of a page names it to the tap by one identifier, the one of its target', async () => {
  const w = world();
  const page = await newPage(w);
  // The target registered the page with this id. What its browser says at a later moment is a second source of the same
  // key: a session attached under it would be one that nothing detaches.
  page.target.linkedBrowser = () => ({ browsingContext: { browserId: -1 } });
  page.pageNetwork.attachSession({ sessionId: () => 'session-1' });
  page.pageNetwork.setFrameGate('frame', true);
  page.pageNetwork.takeTapBodies();
  page.pageNetwork.enableRequestInterception();
  page.pageNetwork.disableRequestInterception();
  page.pageNetwork.sayExtraHeaders();
  page.pageNetwork.dispose();
  page.pageNetwork.sayObservationLevel();
  for (const name of ['attachSession', 'setFrameGate', 'takeFinishedBodies', 'setPageRoad', 'setExtraHeaders', 'detachSession', 'setPageLevel'])
    assert.deepEqual([...new Set(w.tap.of(name).map(call => call[0]))], [page.browserId], name);
});

// BrowserHandler.js alone, with the module of the observer replaced by `observerModule`: what a command asks of it.
function browserHandlerWith(observerModule) {
  const anything = new Proxy(function () {}, { get: () => class {} });
  // What dispose asks of the other modules, beside the one of the observer.
  const modules = {
    'NetworkObserver.js': observerModule,
    'Helper.js': { Helper: class { removeListeners() {} } },
    'LocalStorageWriter.js': { closeLocalStorageWriter() {} },
  };
  const scope = {
    ChromeUtils: { importESModule: url => modules[url.split('/').at(-1)] || anything },
    Services: {}, dump: () => {},
  };
  vm.createContext(scope);
  vm.runInContext(fs.readFileSync(path.join(ROOT, 'protocol', 'BrowserHandler.js'), 'utf8').replace(/^export /gm, '') +
      '\n;globalThis.__names = { BrowserHandler };', scope);
  return Object.create(scope.__names.BrowserHandler.prototype);
}

test('a context that goes takes its road with it, told to the tap once its pages are closed', async () => {
  const w = world();
  w.netTapContextGone(7);
  assert.deepEqual(w.tap.of('setContextRoad'), [[7, false]]);

  const told = [];
  const handler = browserHandlerWith({ netTapContextGone: userContextId => told.push(userContextId) });
  const contextOf = userContextId => {
    const context = { userContextId, removeOnDetach: true };
    context.destroy = () => new Promise(resolve => context.done = resolve);
    return context;
  };
  const [first, second] = [contextOf(7), contextOf(8)];
  const contexts = new Map([['first', first], ['second', second]]);
  handler._enabled = true;
  handler._targetRegistry = { browserContextForId: id => contexts.get(id) };
  handler._createdBrowserContextIds = new Set(['first', 'second']);
  handler._eventListeners = [];
  handler._attachedSessions = new Map();

  const reply = handler['Browser.removeBrowserContext']({ browserContextId: 'first' });
  await settle();
  assert.deepEqual(told, [], 'its pages still make requests');
  first.done();
  await reply;
  assert.deepEqual(told, [7]);

  // A client that leaves without removing its contexts.
  handler.dispose();
  second.done();
  await settle();
  assert.deepEqual(told, [7, 8]);
});

test('the tap stops before the pipe it writes on', () => {
  const source = fs.readFileSync(path.join(ROOT, 'components', 'Juggler.js'), 'utf8');
  const stopTap = source.indexOf('networkObserver.stopTap();');
  const stopPipe = source.indexOf('pipe.stop();');
  assert.ok(stopTap > 0 && stopPipe > stopTap);

  const w = world();
  w.observer.stopTap();
  w.observer.stopTap();
  assert.equal(w.tap.of('stop').length, 1);
});

test('the commands of a context that change what the tap needs tell it, each with the value already set', async () => {
  const told = [];
  const handler = browserHandlerWith({
    netTapContextChanged: context => told.push([context.extraHTTPHeaders?.length, context.requestInterceptionEnabled, context.serviceWorkersBlocked]),
  });
  let done;
  const context = {
    serviceWorkersBlocked: false,
    // As the real one: the flag at once, the unregistrations later.
    async setServiceWorkersBlocked(blocked) {
      this.serviceWorkersBlocked = blocked;
      await new Promise(resolve => done = resolve);
    },
  };
  handler._targetRegistry = { browserContextForId: () => context };
  handler['Browser.setExtraHTTPHeaders']({ browserContextId: 'c', headers: [{ name: 'X-A', value: '1' }] });
  handler['Browser.setRequestInterception']({ browserContextId: 'c', enabled: true });
  const reply = handler['Browser.setServiceWorkersBlocked']({ browserContextId: 'c', blocked: true });
  assert.deepEqual(told, [[1, undefined, false], [1, true, false], [1, true, true]], 'told before anything waits');
  done();
  await reply;
});
