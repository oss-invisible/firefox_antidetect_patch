// A process that another replaces for a root is heard until its end.
//
// The parent binds the channel of a root to the actor of the new process while what the old one said can still be on its
// way. Seen on a candidate under load: the commit of a document left the old process 19 ms before the new actor was bound,
// reached an actor the channel had stopped listening to and was dropped; the barrier of the cut of its navigation went to
// the new process, which knows nothing of that document, and the client's navigation was told interrupted over a document
// that was there. SimpleChannel.letPeerLeave asks the old actor one last question and listens until the answer, or until
// the actor is destroyed; only the commits of documents are handled; the barrier of a held cut and of held requests
// counts once the processes replaced have left (PageHandler._barrierOfEveryProcess). No timer.
//
// The real SimpleChannel, ContentMux, FrameNavigations and PageHandler; the content processes are doubles whose messages
// wait on the wire until the test delivers them, in the order they were sent. No browser.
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

const { Helper } = load('Helper.js', {
  Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } }, Ci: {}, ChromeUtils: { importESModule: () => ({}) },
}, ['Helper']);
const { FrameNavigations } = load('FrameNavigations.js', {}, ['FrameNavigations']);
const { SimpleChannel } = load('SimpleChannel.js', {
  dump: () => {}, ChromeUtils: { importESModule: () => ({ setTimeout }) },
}, ['SimpleChannel']);
const { ContentMux } = load('ContentMux.js', {}, ['ContentMux']);
const { PageHandler } = (() => {
  const scope = { Components: { classes: {}, interfaces: {}, utils: {}, results: {} }, dump: () => {}, setTimeout, clearTimeout };
  scope.ChromeUtils = { importESModule: url => url.endsWith('Helper.js') ? { Helper, EventWatcher: class {} }
      : url.endsWith('Timer.sys.mjs') ? { setTimeout, clearTimeout }
      : url.endsWith('FrameNavigations.js') ? { FrameNavigations } : new Proxy(function () {}, { get: () => class {} }) };
  return load('protocol/PageHandler.js', scope, ['PageHandler']);
})();

const TOP = 'mainframe-1', CHILD = 'subframe-2';
const URL_185 = 'https://a.test/185', URL_186 = 'https://a.test/186';
const never = () => new Promise(() => {});
const turns = async () => { for (let i = 0; i < 5; i++) await new Promise(resolve => setTimeout(resolve, 0)); };

// A content process of one root. What it sends waits in `wire` until `deliver`, which hands it to whatever listens on its
// actor at that moment.
function contentProcess(label) {
  const channel = new SimpleChannel('content-' + label, 'process-' + label);
  const content = { label, channel, asked: [], behavior: {}, wire: [], delivered: [] };
  const handler = new Proxy({}, {
    get: (_, method) => typeof method !== 'string' ? undefined : (...args) => {
      content.asked.push(method);
      return content.behavior[method] ? content.behavior[method](...args) : { answeredBy: label };
    },
  });
  channel.register('page', handler);
  content.actor = {
    actorName: 'JugglerFrame',
    receiveMessage() {},
    sendAsyncMessage(name, obj) {
      queueMicrotask(() => channel._onMessage(structuredClone(obj)));
    },
  };
  channel.setTransport({ sendMessage: obj => content.wire.push(structuredClone(obj)), dispose() {} });
  content.say = (namespace, event, payload) => channel.connect(namespace).emit(event, payload);
  content.deliver = async () => {
    await turns();
    while (content.wire.length) {
      const data = content.wire.shift();
      content.delivered.push(data);
      content.actor.receiveMessage({ data: structuredClone(data) });
      await turns();
    }
  };
  return content;
}

// The parent: the mux, a PageHandler on top of it, and what the client is told of the navigations of each frame.
function parent() {
  const contexts = new Map();
  const top = { id: 1, parent: null, currentWindowGlobal: { isProcessRoot: true, innerWindowId: 10 } };
  contexts.set(TOP, top);
  contexts.set(CHILD, { id: 2, parent: top, currentWindowGlobal: { isProcessRoot: true, innerWindowId: 20 } });
  const pageTarget = { linkedBrowser: () => ({ browsingContext: { id: 1 } }), frameIdToBrowsingContext: id => contexts.get(id) };
  const mux = new ContentMux({ pageTarget, name: 'page', uid: 'parent', createChannel: (name, uid) => new SimpleChannel(name, uid) });

  const client = [];
  const contextsHeard = [];
  const h = Object.create(PageHandler.prototype);
  h._droppedFrameIds = new Set();
  h._pageTarget = pageTarget;
  h._contentChannel = mux;
  h._contentPage = mux.connect('page');
  h._frameNavigations = new FrameNavigations((name, payload) => client.push(`${name} ${payload.navigationId}`));
  mux.register('frames', {
    frameDocumentInserted: p => h._unlessDropped(p.frameId, () => h._onDocumentInserted(p), 'frameDocumentInserted', p),
    frameNavigationStarted: p => h._frameNavigations.onContentNavigationStarted(p.frameId, p.navigationId),
  });
  mux.register('page', { pageExecutionContextCreated: p => contextsHeard.push(p.executionContextId) });

  // A navigation of the frame whose response began and whose request was then cut: the end waits for the barrier.
  const cut = (frameId, navigationId, url) => {
    h._frameNavigations.onDocumentRequest(frameId, navigationId, url);
    assert.equal(h._frameNavigations.onDocumentRequestFailed(frameId, navigationId, 'NS_BINDING_ABORTED', true), true);
    h._confirmCut(frameId, navigationId);
  };
  return { mux, h, client, contextsHeard, cut, contexts };
}

// A root held by `old`, then taken by `next`.
async function replaced(rootId = 1, { old = contentProcess('old'), next = contentProcess('next') } = {}) {
  const w = parent();
  if (rootId !== 1)
    w.mux.bindRoot(1, contentProcess('top').actor, { isMain: true });
  w.mux.bindRoot(rootId, old.actor, { isMain: rootId === 1 });
  await old.deliver();
  return { ...w, old, next, take: () => w.mux.bindRoot(rootId, next.actor, { isMain: rootId === 1 }) };
}

const committed = (frameId, navigationId, url, innerWindowId) =>
    ['frames', 'frameDocumentInserted', { frameId, url, name: '', navigationId, innerWindowId }];

async function commitOnItsWay(rootId, frameId) {
  const w = await replaced(rootId);
  w.h._frameNavigations.onDocumentRequest(frameId, 'nav-185', URL_185);
  w.old.say(...committed(frameId, 'nav-185', URL_185));
  await turns();
  w.take();
  w.cut(frameId, 'nav-185', URL_185);
  await w.next.deliver();
  assert.deepEqual(w.client, ['navigationstarted nav-185'], 'the new process alone does not confirm the cut');
  await w.old.deliver();
  await w.next.deliver();
  w.h._frameNavigations.onDocumentRequest(frameId, 'nav-186', URL_186);
  w.next.say(...committed(frameId, 'nav-186', URL_186));
  await w.next.deliver();
  assert.deepEqual(w.client, [
    'navigationstarted nav-185', 'navigationcommitted nav-185',
    'navigationstarted nav-186', 'navigationcommitted nav-186',
  ]);
}

test('a commit on its way when its process is replaced reaches the client, and the cut of its navigation says nothing', async () => {
  await commitOnItsWay(1, TOP);
});

test('the same for a frame of another site, whose root is replaced', async () => {
  await commitOnItsWay(2, CHILD);
});

test('a cut with no document is told once the process replaced has answered', async () => {
  const w = await replaced();
  w.take();
  w.cut(TOP, 'nav-185', URL_185);
  await w.next.deliver();
  assert.deepEqual(w.client, ['navigationstarted nav-185']);
  await w.old.deliver();
  assert.deepEqual(w.client, ['navigationstarted nav-185', 'navigationaborted nav-185']);
  assert.deepEqual(w.old.asked, ['barrier']);
});

test('a process replaced that never answers holds the cut until its actor is destroyed', async () => {
  const w = await replaced();
  w.old.behavior.barrier = never;
  w.take();
  w.cut(TOP, 'nav-185', URL_185);
  await w.next.deliver();
  await w.old.deliver();
  assert.deepEqual(w.client, ['navigationstarted nav-185']);
  assert.equal(w.mux.unbindRoot(1, w.old.actor), null, 'it was not the one bound any more');
  await turns();
  assert.deepEqual(w.client, ['navigationstarted nav-185', 'navigationaborted nav-185']);
});

test('a document in the back-forward cache answers, and is served as before when it comes back', async () => {
  const w = await replaced();
  w.take();
  await w.next.deliver();
  await w.old.deliver();
  w.mux.bindRoot(1, w.old.actor, { isMain: true });
  const answer = w.mux.connect('page').send('describeNode', { frameId: TOP });
  await w.old.deliver();
  await w.next.deliver();
  await w.old.deliver();
  assert.equal((await answer).answeredBy, 'old');
});

test('of what a replaced process says, only the commits of documents are heard', async () => {
  const w = await replaced();
  w.h._frameNavigations.onDocumentRequest(TOP, 'nav-185', URL_185);
  w.old.say('page', 'pageExecutionContextCreated', { executionContextId: 'of-the-old', auxData: { frameId: TOP } });
  w.old.say('frames', 'frameNavigationStarted', { frameId: TOP, navigationId: 'nav-of-the-old' });
  w.old.say(...committed(TOP, 'nav-185', URL_185));
  await turns();
  w.take();
  await w.old.deliver();
  assert.deepEqual(w.contextsHeard, []);
  assert.deepEqual(w.client, ['navigationstarted nav-185', 'navigationcommitted nav-185']);
});

test('a message of a replaced process that comes twice is handled once', async () => {
  const w = await replaced();
  let commits = 0;
  const onDocumentInserted = w.h._onDocumentInserted.bind(w.h);
  w.h._onDocumentInserted = p => { commits++; onDocumentInserted(p); };
  w.h._frameNavigations.onDocumentRequest(TOP, 'nav-185', URL_185);
  w.old.say(...committed(TOP, 'nav-185', URL_185));
  await turns();
  w.old.wire.push(structuredClone(w.old.wire.at(-1)));
  w.take();
  await w.old.deliver();
  assert.equal(commits, 1);
  assert.deepEqual(w.client, ['navigationstarted nav-185', 'navigationcommitted nav-185']);
});

// The commit of the process that leaves reaches the parent when the parent has the next document already. It is the
// commit of its own document: the next one is still untold, and its navigation waits for its commit.
test('a late commit of the process replaced does not count the parent\'s new document as told', async () => {
  const w = await replaced();
  const toTheClient = [], requests = [];
  Object.assign(w.h, {
    _endWorkersBelow() {}, _forgetFramesBelow() {}, _announceHeldBackFramesBelow() {}, _payReady() {},
    _emitFrameKeyed: (name, payload) => toTheClient.push({ ...payload }),
    _tellNetworkEvent: (name, details) => requests.push(details.navigationId),
  });
  w.h._frameNavigations._emit = (name, payload) => { if (name === 'navigationcommitted') w.h._commitNow(payload); };
  w.h._frameNavigations.onDocumentRequest(TOP, 'nav-185', URL_185);
  w.old.say(...committed(TOP, 'nav-185', URL_185, 10));
  await turns();
  w.take();
  w.contexts.get(TOP).currentWindowGlobal = { isProcessRoot: true, innerWindowId: 11 };
  await w.old.deliver();
  assert.deepEqual(toTheClient.map(p => p.navigationId), ['nav-185']);
  assert.ok(!('innerWindowId' in toTheClient[0]), 'the client is not told which window global it was');
  assert.equal(w.h._toldDocuments().get(TOP), 10);
  w.h._handleNetworkEvent('Network.requestWillBeSent', { navigationId: 'nav-186' }, TOP);
  assert.deepEqual(requests, [], 'the request of the new document waits for its commit');
});

test('the content process says which window global every commit is of', () => {
  const anything = () => new Proxy(function () {}, {
    get: (_, key) => key === Symbol.toPrimitive ? () => '' : anything(), apply: () => anything(),
  });
  const scope = { Components: anything(), Cc: anything(), ChromeUtils: { importESModule: () => anything() } };
  const { PageAgent } = load('content/PageAgent.js', scope, ['PageAgent']);
  const said = [];
  const frame = {
    id: () => TOP, url: () => URL_185, name: () => '', lastCommittedNavigationId: () => 'nav-185',
    domWindow: () => ({ windowGlobalChild: { innerWindowId: 7 } }),
  };
  const agent = {
    _framesChannel: { emit: (name, payload) => said.push([name, payload.innerWindowId]) },
    _frameTree: { frames: () => [frame] },
    _reportExecutionContexts() {}, _reportFrame() {}, leaveCache() {}, _emitAllEvents() {},
  };
  PageAgent.prototype._onDocumentInserted.call(agent, frame, 'nav-185');
  PageAgent.prototype._onDocumentRestored.call(agent, frame);
  assert.deepEqual(said, [['frameDocumentInserted', 7], ['frameDocumentRestored', 7]]);
});
