// A client asks for a world when it first needs it (Runtime.ensureExecutionContext) instead of naming it in an init
// script, which makes it in every document.
//
// The frame answers with the context it has, or makes one in the document it shows. A world asked for is not one the
// init scripts and bindings name, so the documents that come after do not make it. A frame with no context of its own
// yet (no window, or the blank of a frame of another process, not committed) answers when its contexts are made, and
// a frame that goes away tells who waits. Nothing is waited for with a clock.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = file => fs.readFileSync(path.join(ROOT, file), 'utf8');

function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope);
  return scope.__names;
}

const { Helper } = load('Helper.js', {
  Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } },
  Ci: {},
  ChromeUtils: { importESModule: () => ({}) },
}, ['Helper']);

const { FrameTree, Frame } = load('content/FrameTree.js', {
  Components: { interfaces: {}, results: {}, utils: {} },
  ChromeUtils: { importESModule: () => ({ Helper }) },
  dump: () => {},
}, ['FrameTree', 'Frame']);

const { ROUTES, routeOf } = load('ContentMux.js', {}, ['ROUTES', 'routeOf']);

// The text of the method `name` of the class, by matching its braces.
function methodText(code, name) {
  const at = code.search(new RegExp('^  (?:async )?' + name + '[(]', 'm'));
  assert.ok(at >= 0, name + ' is a method');
  const open = code.indexOf('{', code.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < code.length; i++) {
    if (code[i] === '{') depth++;
    else if (code[i] === '}' && --depth === 0)
      return code.slice(at, i + 1);
  }
  throw new Error('unbalanced ' + name);
}

const tick = () => new Promise(resolve => setImmediate(resolve));

// One frame of a tree, with what a window and a runtime do reduced to a log of the contexts made:
// [world, kind of its global]. `refused` is a kind whose context the runtime will not make.
function setup({ refused } = {}) {
  const made = [];
  const emitted = [];
  let contexts = 0;
  const runtime = {
    createExecutionContext(domWindow, global, auxData) {
      if (global.kind === refused)
        throw new Error('no context of kind ' + refused);
      made.push([auxData.name, global.kind]);
      const id = `context-${++contexts}`;
      return { id: () => id, addBinding: () => {}, evaluateScriptSafely: () => {} };
    },
    destroyExecutionContext: () => {},
  };
  let documents = 0;
  const newDocument = () => ({
    windowGlobalChild: { innerWindowId: 100 + ++documents },
    document: { documents },
    location: { href: 'about:blank' },
  });
  let window = newDocument();
  const tree = Object.create(FrameTree.prototype);
  tree._isolatedWorlds = new Map();
  tree._webSocketEventService = { addListener() {}, removeListener() {}, hasListenerFor: () => false };
  tree.emit = (...args) => emitted.push(args);
  const browsingContext = { parent: null };
  tree._rootBrowsingContext = browsingContext;
  const frame = Object.create(Frame.prototype);
  Object.assign(frame, {
    _frameTree: tree,
    _browsingContext: browsingContext,
    _runtime: runtime,
    _frameId: 'the-frame',
    _url: '',
    _worldNameToContext: new Map(),
    _webSocketListenerInnerWindowId: 0,
    _createGlobal: kind => ({ kind }),
    domWindow: () => window,
  });
  tree.frames = () => [frame];
  return {
    tree, frame, made, emitted,
    commit() {
      window = newDocument();
      frame._onGlobalObjectCleared();
    },
  };
}

const worlds = made => made.map(([world]) => world);

test('a world is made in the document that is asked for it, once, with the kind asked', async () => {
  const { frame, made, commit } = setup();
  commit();
  const utility = await frame.ensureWorldContext('utility', 'isolated');
  const caller = await frame.ensureWorldContext('caller', 'caller');
  assert.deepEqual(made, [['', 'main'], ['utility', 'isolated'], ['caller', 'caller']]);
  assert.notEqual(utility, caller);
  assert.equal(await frame.ensureWorldContext('utility', 'isolated'), utility);
  assert.equal(await frame.ensureWorldContext('caller'), caller, 'no kind: the world the frame has');
  assert.equal(made.length, 3);
});

test('a world asked for is not made in the documents that come after', async () => {
  const { tree, frame, made, commit } = setup();
  commit();
  await frame.ensureWorldContext('utility', 'isolated');
  assert.deepEqual([...tree._isolatedWorlds.keys()], []);
  made.length = 0;
  commit();
  assert.deepEqual(worlds(made), ['']);
  await frame.ensureWorldContext('utility', 'isolated');
  assert.deepEqual(worlds(made), ['', 'utility'], 'asked there, made there');
});

test('a world the init scripts name is found, and a kind other than its own is refused', async () => {
  const { tree, frame, made, commit } = setup();
  tree.setInitScripts([{ worldName: 'named', worldKind: 'caller', script: 'S' }]);
  made.length = 0;
  commit();
  assert.deepEqual(made, [['', 'main'], ['named', 'caller']]);
  await frame.ensureWorldContext('named', 'caller');
  assert.equal(made.length, 2);
  assert.throws(() => frame.ensureWorldContext('named', 'isolated'), /already a caller world/);
  assert.throws(() => frame.ensureWorldContext('', 'isolated'), /needs a worldName/);
  assert.throws(() => frame.ensureWorldContext('other', 'main'), /needs a worldName/);
});

test('a script that names a world a client asked for before does not make it a second time', async () => {
  const { tree, frame, made, commit } = setup();
  commit();
  await frame.ensureWorldContext('utility', 'isolated');
  tree.setInitScripts([{ worldName: 'utility', script: 'S' }]);
  assert.deepEqual(worlds(made), ['', 'utility']);
});

test('a frame with no window answers when the contexts of its document are made', async () => {
  const { frame, made, commit } = setup();
  const domWindow = frame.domWindow;
  frame.domWindow = () => undefined;
  let answer;
  const asked = frame.ensureWorldContext('utility', 'isolated');
  asked.then(id => { answer = id; });
  await tick();
  assert.equal(answer, undefined);
  assert.deepEqual(made, []);
  frame.domWindow = domWindow;
  commit();
  assert.equal(await asked, await frame.ensureWorldContext('utility', 'isolated'));
  assert.deepEqual(worlds(made), ['', 'utility']);
});

test('the blank of a frame of another process is not answered: the document that commits is', async () => {
  const { tree, frame, made, commit } = setup();
  const browsingContext = { parent: {} };
  tree._rootBrowsingContext = frame._browsingContext = browsingContext;
  frame.domWindow().document.isUncommittedInitialDocument = true;
  frame._onGlobalObjectCleared();
  let answered = false;
  const asked = frame.ensureWorldContext('utility', 'isolated');
  asked.then(() => { answered = true; });
  await tick();
  assert.equal(answered, false);
  assert.deepEqual(made, []);
  commit();
  await asked;
  assert.deepEqual(worlds(made), ['', 'utility']);
});

test('a context that cannot be made is the error of who asked for it and of nobody else', async () => {
  const { frame, emitted, commit } = setup({ refused: 'caller' });
  const domWindow = frame.domWindow;
  frame.domWindow = () => undefined;
  const caller = frame.ensureWorldContext('caller', 'caller');
  const utility = frame.ensureWorldContext('utility', 'isolated');
  const failed = assert.rejects(caller, /no context of kind caller/);
  frame.domWindow = domWindow;
  commit();
  await failed;
  assert.equal(typeof await utility, 'string');
  assert.equal(emitted.length, 1, 'the document is still told as committed');
});

test('a frame that goes away tells who waits for a world of it', async () => {
  const { frame, made } = setup();
  frame.domWindow = () => undefined;
  const asked = frame.ensureWorldContext('utility', 'isolated');
  const told = assert.rejects(asked, /Failed to find frame with id = the-frame/);
  frame.dispose();
  await told;
  assert.deepEqual(made, []);
});

test('the command reaches the frame it names, and says when there is none', async () => {
  const { _ensureExecutionContext: ensure } =
      new Function('return {\n' + methodText(read('content/PageAgent.js'), '_ensureExecutionContext') + '\n};')();
  const asked = [];
  const frame = { ensureWorldContext: (name, kind) => (asked.push([name, kind]), Promise.resolve('context-7')) };
  const agent = { _frameTree: { frame: id => id === 'here' ? frame : undefined } };
  assert.deepEqual(await ensure.call(agent, { frameId: 'here', worldName: 'utility', worldKind: 'isolated' }),
      { executionContextId: 'context-7' });
  assert.deepEqual(asked, [['utility', 'isolated']]);
  await assert.rejects(ensure.call(agent, { frameId: 'gone', worldName: 'utility' }),
      /Failed to find frame with id = gone/);
  assert.ok(ROUTES.ensureExecutionContext);
  assert.equal(routeOf('ensureExecutionContext', { frameId: 'here' }).kind, 'frame');
});

test('the protocol describes the command', () => {
  const { t, checkScheme } = load('protocol/PrimitiveTypes.js', {}, ['t', 'checkScheme']);
  const { protocol } = load('protocol/Protocol.js', {
    ChromeUtils: { importESModule: () => ({ t }) },
  }, ['protocol']);
  const method = protocol.domains.Runtime.methods.ensureExecutionContext;
  assert.ok(checkScheme(method.params, { frameId: 'f', worldName: 'utility' }));
  assert.ok(checkScheme(method.params, { frameId: 'f', worldName: 'caller', worldKind: 'caller' }));
  assert.equal(checkScheme(method.params, { frameId: 'f', worldName: 'utility', worldKind: 'main' }), false);
  assert.ok(checkScheme(method.returns, { executionContextId: 'context-1' }));
  assert.match(read('protocol/PageHandler.js'), /\['Runtime\.ensureExecutionContext'\]/);
});
