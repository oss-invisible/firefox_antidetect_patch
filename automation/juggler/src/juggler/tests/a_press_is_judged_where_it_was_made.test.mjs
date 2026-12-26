// A click on a button that the page rebuilds: where a press was made is judged from the record taken when it was made.
//
// The record of where a pointer event landed was taken in the system group, AFTER the page's own listeners (the system
// group is dispatched after all of the default one), and the verdict asked `node.contains(target)` once the event had
// been handled. A button that replaced its own content as it was pressed, or a menu that opened at the pointerdown,
// was therefore answered "did not reach the element" although it had been pressed. The record is now taken in the
// default group on the chrome event handler, before every listener of the page, with the chain of the elements that
// show the target; the pointerdown counts for the mousedown after it. The release also says what the driver needs to
// decide whether to press again: whether the element is still there, whether the page had a click, and whether, at the
// first frame after the press, the press had taken the point from the element.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import v8 from 'node:v8';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

import { ContentMux } from '../ContentMux.js';

// a collection on demand, to see what is still held
v8.setFlagsFromString('--expose-gc');
const collectGarbage = vm.runInNewContext('gc');

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = file => fs.readFileSync(path.join(ROOT, file), 'utf8');
const agentSource = read('content/PageAgent.js');

function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope);
  return scope.__names;
}

const Ci = { nsIChannel: class {}, nsIWebProgressListener: { STATE_STOP: 0x10 }, nsIWebNavigation: {} };
const Cr = { NS_BINDING_ABORTED: 0x804b0002 };
const { Helper } = load('Helper.js', {
  Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } },
  Ci, Cr,
  ChromeUtils: { importESModule: () => ({}) },
}, ['Helper']);
const { FrameTree } = load('content/FrameTree.js', {
  Components: { interfaces: Ci, results: Cr, utils: {} },
  ChromeUtils: { importESModule: () => ({ Helper }) },
  Services: { tm: { dispatchToMainThread: fn => fn() } },
  dump: () => {},
}, ['FrameTree']);

// The text of the method `name` of a class, by matching its braces.
function methodText(source, name) {
  const at = source.search(new RegExp('^  ' + name + '\\(', 'm'));
  assert.ok(at >= 0, name + ' is a method');
  const open = source.indexOf('{', source.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < source.length; i++) {
    if (source[i] === '{') depth++;
    else if (source[i] === '}' && --depth === 0)
      return source.slice(at, i + 1);
  }
  throw new Error('unbalanced ' + name);
}

// A document as far as the record and the verdict read it: nodes with their parents, a slot, a shadow root.
function world() {
  const observers = [];
  const state = {top: null};
  const window = {
    IntersectionObserver: class {
      constructor(callback) { this.callback = callback; this.gone = false; observers.push(this); }
      observe() {}
      disconnect() { this.gone = true; }
    },
    windowUtils: {nodesFromRect: () => (state.top ? [state.top] : [])},
  };
  const doc = {nodeType: 9, nodeName: '#document', parentNode: null, defaultView: window, isSameNode(o) { return this === o; }};
  const node = (name, parent, extra = {}) => ({
    nodeType: 1, tagName: name.toUpperCase(), id: '', classList: [], parentNode: parent, openOrClosedAssignedSlot: null,
    ownerDocument: doc,
    get isConnected() {
      let n = this;
      while (n.parentNode || (n.nodeType === 11 && n.host))
        n = n.parentNode || n.host;
      return n === doc;
    },
    isSameNode(o) { return this === o; },
    contains(o) {
      for (let n = o; n; n = n.parentNode) {
        if (n === this)
          return true;
      }
      return false;
    },
    ...extra,
  });
  const html = node('html', doc);
  doc.documentElement = html;
  const body = node('body', html);
  return {window, doc, html, body, node, observers, state};
}

// The tree of a root, with the listeners it really installs, and the agent's methods that judge a landing.
function setup() {
  const w = world();
  const listeners = [];
  const chromeEventHandler = {
    addEventListener: (type, fn, options) => listeners.push({type, fn, options}),
    removeEventListener() {},
  };
  const tree = Object.create(FrameTree.prototype);
  const current = {node: null};
  Object.assign(tree, {
    _pointerLanding: new Map(),
    _firstFrameWatch: null,
    _inputEventListeners: [],
    emit() {},
    frame: () => ({unsafeObject: () => current.node}),
  });
  tree._installMainFrameInputListeners({chromeEventHandler});
  globalThis.Services = {appinfo: {processID: 1}};
  // the methods this code has: against the code before the fix each test fails for what it looks at, not at the setup
  const names = ['_armLanding', '_disarmLanding', '_pruneArmedLandings', '_landingVerdictsFor', '_landingOn',
                 '_clickLandedOn']
      .filter(name => new RegExp('^  ' + name + '\\(', 'm').test(agentSource));
  const agent = new Function('return {\n' + names.map(name => methodText(agentSource, name)).join(',\n') + '\n};')();
  Object.assign(agent, {_armedLandings: new Map(), _armedSeen: new Map(), _lastLandingToken: 0, _frameTree: tree});
  const fire = (type, target, extra = {}) => {
    for (const listener of listeners) {
      if (listener.type === type)
        listener.fn({type, target, composedTarget: target, isTrusted: true, button: 0, clientX: 5, clientY: 5, ...extra});
    }
  };
  const arm = element => {
    current.node = element;
    return agent._armLanding({frameId: 'f', objectId: 'o'}).token;
  };
  const verdicts = token => agent._landingVerdictsFor()[token];
  return {...w, listeners, tree, agent, fire, arm, verdicts, current};
}

test('the listeners are of the default group, in capture: before every listener of the page', () => {
  const {listeners} = setup();
  const options = Object.fromEntries(listeners.map(listener => [listener.type, listener.options]));
  for (const type of ['pointerdown', 'mousemove', 'mousedown', 'mouseup', 'click', 'auxclick', 'contextmenu']) {
    assert.ok(options[type], type + ' is listened to');
    assert.equal(options[type].capture, true, type);
    assert.ok(!options[type].mozSystemGroup, type + ' is not in the system group, which comes after the page');
  }
  assert.equal(options.dragstart.mozSystemGroup, true);
});

test('a button that takes its icon away as it is pressed was pressed', () => {
  const {body, node, fire, arm, verdicts} = setup();
  const button = node('button', body);
  const icon = node('svg', button);
  const token = arm(button);
  fire('mousedown', icon);
  icon.parentNode = null;                                       // the page's handler, after the record
  assert.equal(verdicts(token).mousedown.landed, true);
});

test('a press counts where its pointerdown found it: the content replaced between them does not move it', () => {
  const {body, node, fire, arm, verdicts} = setup();
  const button = node('button', body);
  const icon = node('svg', button);
  const token = arm(button);
  fire('pointerdown', icon);
  icon.parentNode = null;
  fire('mousedown', body);                                      // retargeted to what is left there
  assert.equal(verdicts(token).mousedown.landed, true);
  assert.equal(verdicts(token).mousemove.landed, false, 'the pointerdown counts for the press alone');
});

test('content in a slot of a shadow tree counts for the elements that show it', () => {
  const {body, doc, node, fire, arm, verdicts} = setup();
  const host = node('my-button', body);
  const shadow = {nodeType: 11, nodeName: '#document-fragment', parentNode: null, host, ownerDocument: doc,
                  isSameNode(o) { return this === o; }};
  const button = node('button', shadow);
  const slot = node('slot', button);
  const label = node('span', host, {openOrClosedAssignedSlot: slot});
  const token = arm(button);
  fire('mousedown', label);
  assert.equal(verdicts(token).mousedown.landed, true);
});

test('an event the page made itself is not recorded', () => {
  const {body, node, fire, arm, verdicts} = setup();
  const button = node('button', body);
  const token = arm(button);
  fire('mousedown', button, {isTrusted: false});
  assert.equal(verdicts(token).mousedown.seen, 0);
});

test('the release says whether the element is still there and whether the page had a click', () => {
  const {body, node, fire, arm, verdicts, agent, current} = setup();
  const button = node('button', body);
  const token = arm(button);
  fire('mousedown', button);
  button.parentNode = null;                                     // an independent redraw during the press
  const again = node('button', body);
  fire('mouseup', again);
  let release = verdicts(token).mouseup;
  assert.equal(release.kept, false);
  assert.equal(release.landed, false);
  assert.equal(release.clicked, false);
  fire('click', again);
  release = verdicts(token).mouseup;
  assert.equal(release.clicked, true);
  // the element the selector resolves now is the one the click reached; the old one is not
  current.node = again;
  assert.deepEqual(agent._clickLandedOn({frameId: 'f', objectId: 'o', since: release.clickBase}), {landed: true});
  assert.deepEqual(agent._clickLandedOn({frameId: 'f', objectId: 'o', since: release.clickBase + 1}), {landed: false},
                   'only a click the page had after `since`');
  current.node = button;
  assert.deepEqual(agent._clickLandedOn({frameId: 'f', objectId: 'o', since: release.clickBase}), {landed: false});
});

test('a press that turns the pointer events off shows it at the first frame: the point is no longer the element\'s', () => {
  const {html, body, node, fire, arm, verdicts, observers, state} = setup();
  const button = node('button', body);
  const token = arm(button);
  fire('mousedown', button);
  assert.ok(!('covered' in verdicts(token).mouseup), 'no frame yet: nothing to say');
  state.top = html;                                             // the body takes no pointer events any more
  observers.at(-1).callback();
  assert.equal(observers.at(-1).gone, true, 'one look, then the observer goes');
  fire('mouseup', html);
  const release = verdicts(token).mouseup;
  assert.equal(release.landed, false);
  assert.equal(release.kept, true);
  assert.equal(release.covered, true);
});

test('covered is not said of an element still under the point, nor of one that was taken out of the document', () => {
  const {body, node, fire, arm, verdicts, observers, state} = setup();
  const button = node('button', body);
  const icon = node('svg', button);
  let token = arm(button);
  fire('mousedown', button);
  state.top = icon;
  observers.at(-1).callback();
  assert.equal(verdicts(token).mouseup.covered, false);
  const gone = node('button', body);
  token = arm(gone);
  fire('mousedown', gone);
  gone.parentNode = null;                                       // removed before the frame: not covered, gone
  state.top = node('button', body);
  observers.at(-1).callback();
  assert.equal(verdicts(token).mouseup.covered, false);
});

test('a point with nothing under it is not the element\'s, and the press of an earlier gesture says nothing', () => {
  const {body, node, fire, arm, verdicts, observers} = setup();
  const button = node('button', body);
  let token = arm(button);
  fire('mousedown', button);
  observers.at(-1).callback();                                  // the root takes no pointer events either
  fire('mouseup', body);
  assert.equal(verdicts(token).mouseup.covered, true);
  token = arm(button);
  fire('mouseup', button);                                      // no press reached this document this time
  assert.ok(!('covered' in verdicts(token).mouseup));
});

test('the press of a release is known even when the landing of the release was armed after it', () => {
  const {body, node, fire, arm, verdicts, observers} = setup();
  const button = node('button', body);
  fire('mousedown', button);
  const token = arm(button);                                    // the arm of the release, behind its press
  observers.at(-1).callback();                                  // nothing is under the point any more
  fire('mouseup', body);
  assert.equal(verdicts(token).mouseup.covered, true);
});

test('a new press lets go of the look at the one before', () => {
  const {body, node, fire, observers} = setup();
  const button = node('button', body);
  fire('mousedown', button);
  fire('mousedown', button);
  assert.equal(observers[0].gone, true);
  assert.equal(observers[1].gone, false);
});

test('the protocol declares what the release says and the question about a click, routed to the root of the frame', async () => {
  const {t, checkScheme} = load('protocol/PrimitiveTypes.js', {}, ['t', 'checkScheme']);
  const {protocol} = load('protocol/Protocol.js', {ChromeUtils: {importESModule: () => ({t})}}, ['protocol']);
  const methods = protocol.domains.Page.methods;
  const landing = {type: 'mouseup', landed: false, seen: 3, on: 'html', kept: true, clicked: false, clickBase: 2,
                   covered: true};
  assert.equal(checkScheme(methods.dispatchMouseEvent.returns, {landing}), true);
  assert.equal(checkScheme(methods.clickLandedOn.params, {frameId: 'f', objectId: 'o', since: 2}), true);
  assert.equal(checkScheme(methods.clickLandedOn.returns, {landed: false}), true);
  assert.match(read('protocol/PageHandler.js'),
               /async \['Page\.clickLandedOn'\]\(options\) \{\s*return await this\._contentPage\.send\('clickLandedOn', options\);/);
  assert.match(agentSource, /clickLandedOn: this\._clickLandedOn\.bind\(this\),/);
  const mux = new ContentMux({pageTarget: {}, name: 'x', createChannel: () => ({})});
  mux.rootOf = () => 10;
  let sent;
  mux._sendToRoot = async (connector, rootId) => { sent = rootId; return {landed: true}; };
  assert.deepEqual(await mux._dispatch({namespace: 'page'}, 'clickLandedOn', [{frameId: 'f', objectId: 'o', since: 0}], {}),
                   {landed: true});
  assert.equal(sent, 10);
});

// An element the page takes out of its document is let go by Firefox once the release has been handled, and a page tells
// with a WeakRef or a FinalizationRegistry: what we record of an event, and the landings we arm, hold nothing strongly.
test('no node of the page is kept alive by the record of its pointer events, its clicks or an armed landing', async () => {
  const {body, node, fire, arm, observers, state, current} = setup();
  let button = node('button', body);
  let icon = node('svg', button);
  const held = {button: new WeakRef(button), icon: new WeakRef(icon)};
  arm(button);
  fire('mousemove', icon);
  fire('pointerdown', icon);
  fire('mousedown', icon);
  state.top = icon;
  observers.at(-1).callback();
  fire('mouseup', icon);
  fire('click', icon);
  // the page takes the button out, and nothing of the test holds it
  button.parentNode = null;
  button = icon = null;
  state.top = null;
  current.node = null;
  await new Promise(resolve => setImmediate(resolve));
  collectGarbage();
  assert.deepEqual(Object.keys(held).filter(name => held[name].deref()), []);
});

test('the release lets go of the look at the point of its press', () => {
  const {body, node, fire, observers} = setup();
  const button = node('button', body);
  fire('mousedown', button);
  assert.equal(observers[0].gone, false);
  fire('mouseup', button);
  assert.equal(observers[0].gone, true);
});

test('an armed landing goes when its verdict has been read: the mux tells the root that holds it', async () => {
  const {body, node, arm, agent} = setup();
  const token = arm(node('button', body));
  agent._disarmLanding({token});
  assert.equal(agent._armedLandings.size, 0);
  assert.equal(agent._armedSeen.size, 0);

  const mux = new ContentMux({pageTarget: {}, name: 'x', createChannel: () => ({})});
  const sent = [];
  mux.sendTo = async (...args) => { sent.push(args); };
  mux._armed.set(3, {rootId: 7, rootToken: 9});
  assert.deepEqual(mux.takeArmed(3), {rootId: 7, rootToken: 9});
  assert.equal(mux.takeArmed(3), undefined, 'read once');
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(sent, [[7, 'page', 'disarmLanding', {token: 9}]]);
  // a root that is gone took its landings along: nothing is thrown at whoever reads the verdict
  mux.sendTo = () => { throw new Error('no root'); };
  mux._armed.set(4, {rootId: 7, rootToken: 10});
  assert.deepEqual(mux.takeArmed(4), {rootId: 7, rootToken: 10});
  await new Promise(resolve => setImmediate(resolve));
});
