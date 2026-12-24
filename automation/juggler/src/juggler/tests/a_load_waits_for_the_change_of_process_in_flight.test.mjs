// A load of the client that starts while Firefox moves the page to another process waits for the move to end.
//
// A load started then goes to the browsing context the move replaces, and the parent ends it with NS_BINDING_ABORTED
// "Process Switch Abort: replaced browsing context" (DocumentLoadListener::MaybeTriggerProcessSwitch): 33 goto of 33
// issued within 10 ms of the response of a cross-site location.replace. The real PageHandler and the real SwitchGate
// run here on a <browser> whose method the engine calls as CanonicalBrowsingContext::ChangeRemoteness does: through
// the XPCOM proxy of the element (getInterfaceProxy, toolkit/content/customElements.js), which reads the property
// from the element itself.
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

class EventEmitter {
  constructor() { this.listeners = new Map(); }
  on(name, listener) { this.listeners.set(name, [...(this.listeners.get(name) || []), listener]); }
  off(name, listener) { this.listeners.set(name, (this.listeners.get(name) || []).filter(l => l !== listener)); }
  once() {}
  emit(name, ...args) { for (const listener of [...(this.listeners.get(name) || [])]) listener(name, ...args); }
}

function observers() {
  const byTopic = new Map();
  return {
    addObserver: (handler, topic) => byTopic.set(topic, [...(byTopic.get(topic) || []), handler]),
    removeObserver: (handler, topic) => byTopic.set(topic, (byTopic.get(topic) || []).filter(h => h !== handler)),
    notify: (subject, topic, data) => { for (const handler of byTopic.get(topic) || []) handler(subject, topic, data); },
  };
}

const Events = (...names) => Object.fromEntries(names.map(name => [name, Symbol(name)]));
const anything = () => new Proxy({}, { get: () => class {} });

function modulesOn(obs) {
  const modules = {
    'resource://gre/modules/EventEmitter.sys.mjs': { EventEmitter },
    'resource://gre/modules/NetUtil.sys.mjs': { NetUtil: { newURI: spec => ({ spec, hasRef: false }) } },
  };
  const Services = { obs, io: { newURI: spec => ({ spec }) }, scriptSecurityManager: { getSystemPrincipal: () => ({}) } };
  const { Helper } = load('Helper.js', {
    Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } },
    Ci: {},
    Services,
    ChromeUtils: { importESModule: url => modules[url] || {} },
  }, ['Helper']);
  modules['resource://gre/modules/juggler/Helper.js'] = { Helper, EventWatcher: class {} };
  for (const name of ['FrameLifecycle', 'FrameNavigations']) {
    modules[`resource://gre/modules/juggler/${name}.js`] =
        load(`${name}.js`, { ChromeUtils: { importESModule: url => modules[url] } }, [name]);
  }
  return { modules, Services, Helper };
}

function theSwitchGate() {
  const { SwitchGate } = load('TargetRegistry.js', {
    ChromeUtils: { importESModule: anything, generateQI: () => () => {} },
    Ci: {}, Cc: {}, Components: { interfaces: {}, classes: {}, results: {}, utils: {} }, Services: {},
  }, ['SwitchGate: typeof SwitchGate === "function" ? SwitchGate : undefined']);
  return SwitchGate;
}

// The <browser>: an element with the method of its class on the prototype, and its events.
class FakeBrowser {
  constructor() { this.listeners = new Map(); this.calls = []; }
  prepareToChangeRemoteness() { this.calls.push(this); return Promise.resolve('flushed'); }
  addEventListener(type, listener) { this.listeners.set(type, [...(this.listeners.get(type) || []), listener]); }
  removeEventListener(type, listener) { this.listeners.set(type, (this.listeners.get(type) || []).filter(l => l !== listener)); }
  dispatch(type) { for (const listener of [...(this.listeners.get(type) || [])]) listener({ type }); }
}

function makePage() {
  const obs = observers();
  const { modules, Services, Helper } = modulesOn(obs);
  const helper = new Helper();
  const network = {};
  helper.decorateAsEventEmitter(network);
  modules['resource://gre/modules/juggler/NetworkObserver.js'] = {
    NetworkObserver: class {},
    PageNetwork: { forPageTarget: () => network, Events: Events('Request', 'Response', 'RequestFinished', 'RequestFailed') },
  };
  modules['resource://gre/modules/juggler/TargetRegistry.js'] = {
    PageTarget: { Events: Events('DialogOpened', 'ContentDetached', 'Crashed', 'ScreencastFrame') },
  };
  const { PageHandler } = load('protocol/PageHandler.js', {
    Components: { classes: {}, interfaces: { nsIWebNavigation: {}, nsIReferrerInfo: {} }, utils: {}, results: {}, Constructor: () => class {} },
    Services,
    ChromeUtils: { importESModule: url => modules[url] || anything() },
    dump: () => {},
  }, ['PageHandler']);

  const loads = [];
  let nextId = 100;
  const context = (parent = null) => {
    const bc = {
      id: nextId++, parent, browserId: 9, isContent: true, webProgress: {}, currentRemoteType: 'web', children: [],
      embedderElement: { canGoBackIgnoringUserInteraction: true, canGoForward: true },
      loadURI: uri => loads.push(['loadURI', bc.id, uri.spec]),
      goBack: () => loads.push(['goBack', bc.id]),
      goForward: () => loads.push(['goForward', bc.id]),
    };
    if (parent) parent.children.push(bc);
    return bc;
  };

  const browser = new FakeBrowser();
  const tasks = [];
  const SwitchGate = theSwitchGate();
  const page = { loads, browser, top: context(), obs, context };
  const target = {
    linkedBrowser: () => ({ browsingContext: page.top }),
    frameIdToBrowsingContext: frameId => frameId === 'mainframe-9' ? page.top : page.top.children[0],
    switchGate: SwitchGate && new SwitchGate(browser, callback => tasks.push(callback)),
    activateAndRun: async callback => callback(),
    _tab: { linkedBrowser: { ownerDocument: { getElementById: () => ({ doCommand: () => loads.push(['reload']) }) } } },
  };
  helper.decorateAsEventEmitter(target);
  const events = [];
  const channel = { connect: () => ({ send() {}, emit() {}, dispose() {} }), register: () => () => {} };
  page.handler = new PageHandler(target, { emitEvent: (name, payload) => events.push([name, payload]) }, channel);
  page.target = target;
  page.events = events;
  page.runTasks = () => { for (const task of tasks.splice(0)) task(); };
  // The parent decides to move the navigation, then ChangeRemoteness calls the <browser> through its XPCOM proxy.
  page.changeStarts = loadIdentifier => {
    obs.notify(page.top, 'juggler-navigation-moved', `${loadIdentifier} 5555`);
    return browser['prepareToChangeRemoteness'].apply(browser, []);
  };
  // FinishTopContent: the context is replaced, then `DidChangeBrowserRemoteness`.
  page.changeEnds = () => {
    page.top = context();
    browser.dispatch('DidChangeBrowserRemoteness');
  };
  return page;
}

const turns = async () => { for (let i = 0; i < 10; i++) await null; };
const goto = page => page.handler['Page.navigate']({ frameId: 'mainframe-9', url: 'http://c.test/next' });

test('with no change in flight the load starts inside the command, as before', () => {
  const page = makePage();
  goto(page);
  assert.deepEqual(page.loads, [['loadURI', page.top.id, 'http://c.test/next']]);
});

test('a goto during a change waits, and loads into the context that replaced the old one', async () => {
  const page = makePage();
  const old = page.top.id;
  page.changeStarts(1);
  const answer = goto(page);
  await turns();
  assert.deepEqual(page.loads, []);
  page.changeEnds();
  await turns();
  assert.deepEqual(page.loads, [], 'the parent resumes the load of the change after the event: one task later');
  page.runTasks();
  await answer;
  assert.notEqual(page.top.id, old);
  assert.deepEqual(page.loads, [['loadURI', page.top.id, 'http://c.test/next']]);
});

test('the method of the element still runs, on the element, and its promise is the one the engine gets', async () => {
  const page = makePage();
  assert.equal(await page.changeStarts(1), 'flushed');
  assert.deepEqual(page.browser.calls, [page.browser]);
});

test('a change that fails is over when the navigation that asked for it ends', async () => {
  const page = makePage();
  page.handler._handleNetworkEvent('Network.requestWillBeSent', { requestId: '1', navigationId: 'nav-1', url: 'http://c.test/a' }, 'mainframe-9');
  page.handler._handleNetworkEvent('Network.requestWillBeSent', { requestId: '2', navigationId: 'nav-2', url: 'http://c.test/f' }, 'subframe-1');
  page.changeStarts(1);
  goto(page);
  page.handler._onFrameNavigationEvent('navigationaborted', { frameId: 'subframe-1', navigationId: 'nav-2' }, 'subframe-1');
  await turns();
  assert.deepEqual(page.loads, [], 'another navigation ending ends no change');
  page.handler._handleNetworkEvent('Network.requestFailed', { requestId: '1', errorCode: 'NS_BINDING_ABORTED', navigationId: 'nav-1' }, 'mainframe-9');
  await turns();
  assert.equal(page.loads.length, 1);
});

test('a page closed, or whose process crashed, releases the wait and gives the element back', async () => {
  const page = makePage();
  page.changeStarts(1);
  goto(page);
  await turns();
  assert.deepEqual(page.loads, []);
  page.target.switchGate.dispose();
  await turns();
  assert.equal(page.loads.length, 1);
  assert.ok(!Object.hasOwn(page.browser, 'prepareToChangeRemoteness'));
  assert.equal(page.browser.listeners.get('DidChangeBrowserRemoteness').length, 0);
});

test('a change that replaces one in flight keeps the wait: the end of the first releases nothing', async () => {
  const page = makePage();
  page.changeStarts(1);
  goto(page);
  page.changeEnds();
  page.changeStarts(2);
  page.runTasks();
  await turns();
  assert.deepEqual(page.loads, []);
  page.changeEnds();
  page.runTasks();
  await turns();
  assert.equal(page.loads.length, 1);
});

for (const [command, load] of [['Page.goBack', 'goBack'], ['Page.goForward', 'goForward'], ['Page.reload', 'reload']]) {
  test(`${command} waits for the change in flight`, async () => {
    const page = makePage();
    page.changeStarts(1);
    const answer = page.handler[command]({});
    await turns();
    assert.deepEqual(page.loads, []);
    page.changeEnds();
    page.runTasks();
    await answer;
    assert.equal(page.loads.length, 1);
    assert.equal(page.loads[0][0], load);
  });
}

test('a load of a frame does not wait for the change of the top', () => {
  const page = makePage();
  const frame = page.context(page.top);
  page.changeStarts(1);
  page.handler['Page.navigate']({ frameId: 'subframe-' + frame.id, url: 'http://c.test/frame' });
  assert.deepEqual(page.loads, [['loadURI', frame.id, 'http://c.test/frame']]);
});
