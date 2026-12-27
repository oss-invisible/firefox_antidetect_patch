// A function a client exposes is made by content/ExposedFunctions.js on the privileged side: no JavaScript of ours in
// the page's world. Here: what a call says (the arguments, in the shape the client reads), how they are read (the
// page's getters, toJSON and traps, in Playwright's order), what an answer becomes (the page's own objects, filled by
// definition), and the life of the function (removal, a context that is gone). That the function is native and leaves
// no frame is only visible in the browser: the e2e of the exposed functions reads it from a page.
//
// The page is a vm context of its own; the privileged side is another. Cu is the engine's, as far as it is used here:
// an export is the function itself, a waiver is the object.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { load } from './_engine.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = file => fs.readFileSync(path.join(ROOT, file), 'utf8');
const plain = value => JSON.parse(JSON.stringify(value));

function world() {
  const page = vm.createContext({});
  const inPage = source => vm.runInContext(source, page);
  const pageGlobal = inPage('globalThis');
  const domWindow = inPage('class Node {} class Document extends Node {} class Window {} ({Window, Document, Node})');
  domWindow.URL = URL;
  domWindow.location = { href: 'http://page.test/a' };
  const foreign = new WeakSet();
  const handed = [];  // what was given to exportFunction
  const scope = vm.createContext({
    Debugger: function Debugger() {},
    Cu: {
      exportFunction: (fn, target, options) => {
        handed.push(fn);
        if (options?.defineAs)
          target[options.defineAs] = fn;
        return fn;
      },
      createObjectIn: () => inPage('({})'),
      waiveXrays: object => object,
      isRemoteProxy: object => foreign.has(object),
      getObjectPrincipal: () => ({ subsumesConsideringDomain: () => true }),
      isDeadWrapper: () => false,
    },
    atob,
    btoa,
    dump: () => {},
  });
  vm.runInContext(read('content/Runtime.js'), scope);
  vm.runInContext(read('content/ExposedFunctions.js'), scope);
  const ExposedFunctions = vm.runInContext('ExposedFunctions', scope);
  const calls = [];
  const exposed = new ExposedFunctions({ _id: 'ctx-7', _contextGlobal: pageGlobal, _domWindow: domWindow },
                                       call => calls.push(call));
  return { exposed, calls, inPage, pageGlobal, domWindow, foreign, scope, handed };
}

// The arguments a page passes, as the call says them.
function said(source) {
  const w = world();
  w.exposed.add('f');
  w.inPage(`f(...${source})`);
  return { args: plain(w.calls[0].args), w };
}

test('the function is assigned on the page global under its name, and takes no declared argument', () => {
  const { exposed, pageGlobal, inPage, handed } = world();
  exposed.add('foo');
  // The engine gives the export the arity of this function, a rest parameter counted: no formal is declared at all.
  assert.match(String(handed[0]), /^[^(]*\(\s*\)/);
  const descriptor = plain(inPage("Object.getOwnPropertyDescriptor(globalThis, 'foo')") && {
    enumerable: inPage("Object.getOwnPropertyDescriptor(globalThis, 'foo').enumerable"),
    writable: inPage("Object.getOwnPropertyDescriptor(globalThis, 'foo').writable"),
    configurable: inPage("Object.getOwnPropertyDescriptor(globalThis, 'foo').configurable"),
  });
  assert.deepEqual(descriptor, { enumerable: true, writable: true, configurable: true });
  assert.equal(pageGlobal.foo.length, 0);
  assert.equal(pageGlobal.foo.prototype, undefined);
});

test('a call returns a promise of the page and says its name, its number, its arguments and its address', () => {
  const { exposed, calls, inPage } = world();
  exposed.add('foo');
  assert.equal(inPage("foo(1, 'a') instanceof Promise"), true);
  inPage('foo()');
  assert.deepEqual(plain(calls), [
    { executionContextId: 'ctx-7', name: 'foo', seq: 1, args: [{ n: 1 }, { s: 'a' }], address: 'http://page.test/a' },
    { executionContextId: 'ctx-7', name: 'foo', seq: 2, args: [], address: 'http://page.test/a' },
  ]);
});

test('the event of a call, and the commands of the functions, are what the protocol declares', () => {
  const { t, checkScheme } = load('protocol/PrimitiveTypes.js', {}, ['t', 'checkScheme']);
  const { protocol } = load('protocol/Protocol.js', { ChromeUtils: { importESModule: () => ({ t }) } }, ['protocol']);
  const { Page, Browser, Runtime } = protocol.domains;
  const { exposed, calls, inPage } = world();
  exposed.add('foo');
  inPage('foo([1, {a: null}])');
  const details = {};
  assert.ok(checkScheme(Page.events.bindingCalled, calls[0], details), details.error);
  assert.deepEqual(Object.keys(Page.methods.addBinding.params), ['worldName', 'name']);
  assert.deepEqual(Object.keys(Page.methods.removeBinding.params), ['worldName', 'name']);
  assert.deepEqual(Object.keys(Browser.methods.addBinding.params), ['browserContextId', 'worldName', 'name']);
  assert.deepEqual(Object.keys(Browser.methods.removeBinding.params), ['browserContextId', 'worldName', 'name']);
  const rejection = { executionContextId: 'c', seq: 1, error: { name: 'Error', message: 'no' } };
  assert.ok(checkScheme(Runtime.methods.deliverBindingResult.params, rejection, details), details.error);
  const value = { executionContextId: 'c', seq: 1, result: { o: [], id: 1 } };
  assert.ok(checkScheme(Runtime.methods.deliverBindingResult.params, value, details), details.error);
  const handler = read('protocol/PageHandler.js');
  for (const method of ['Page.addBinding', 'Page.removeBinding', 'Runtime.deliverBindingResult'])
    assert.ok(handler.includes(`async ['${method}']`), method);
  assert.ok(read('protocol/BrowserHandler.js').includes("async ['Browser.removeBinding']"));
});

test('every kind of value is said as the client reads it', () => {
  const { args } = said(`[
    1, 'a', true, null, undefined, NaN, -0, -Infinity, 10n, new Date(5), new Date(NaN), /a+/g,
    [1, [2]], {b: 1, a: {c: 2}}, new Uint8Array([1, 2, 255]), new Int16Array([1]), new ArrayBuffer(2),
    function() {}, Symbol('s'), [function() {}, Symbol('s')], {f() {}, s: Symbol('s')},
  ]`);
  assert.deepEqual(args, [
    { n: 1 }, { s: 'a' }, { b: true }, { v: 'null' }, { v: 'undefined' }, { v: 'NaN' }, { v: '-0' }, { v: '-Infinity' },
    { bi: '10' }, { d: '1970-01-01T00:00:00.005Z' }, { d: '1970-01-01T00:00:00.000Z' }, { r: { p: 'a+', f: 'g' } },
    { a: [{ n: 1 }, { a: [{ n: 2 }], id: 2 }], id: 1 },
    { o: [{ k: 'b', v: { n: 1 } }, { k: 'a', v: { o: [{ k: 'c', v: { n: 2 } }], id: 2 } }], id: 1 },
    { ta: { b: 'AQL/', k: 'ui8' } }, { ta: { b: 'AQA=', k: 'i16' } }, { ab: { b: 'AAA=' } },
    { v: 'null' }, { v: 'undefined' }, { a: [{ v: 'null' }, { v: 'undefined' }], id: 1 },
    { o: [{ k: 'f', v: { v: 'undefined' } }, { k: 's', v: { v: 'undefined' } }], id: 1 },
  ]);
});

test('an error is said with its name, its message and a stack that starts with both', () => {
  const { args } = said("[Object.assign(new TypeError('bad'), {stack: 'at x'}), {__proto__: {name: 'Error'}, message: 'm', stack: 'Error: m\\nat y'}]");
  assert.deepEqual(args[0], { e: { n: 'TypeError', m: 'bad', s: 'TypeError: bad\nat x' } });
  assert.deepEqual(args[1], { e: { n: 'Error', m: 'm', s: 'Error: m\nat y' } });
});

test('a value seen twice in one argument is a reference, and each argument is numbered on its own', () => {
  const { args } = said('(() => { const o = {}; o.self = o; const list = [o, o]; return [list, o]; })()');
  assert.deepEqual(args[0], { a: [{ o: [{ k: 'self', v: { ref: 2 } }], id: 2 }, { ref: 2 }], id: 1 });
  assert.deepEqual(args[1], { o: [{ k: 'self', v: { ref: 1 } }], id: 1 });
});

test('the page\'s getters and toJSON run once each, in the order of the keys', () => {
  const { args, w } = said(`(() => {
    globalThis.read = [];
    return [{
      get first() { read.push('first'); return 1; },
      get broken() { read.push('broken'); throw new Error('no'); },
      nested: { get second() { read.push('second'); return 2; } },
      get toJSON() { read.push('toJSON'); return () => 3; },
    }, { toJSON() { read.push('own'); return 4; } }, Object.create({ toJSON() { read.push('inherited'); return [5]; } })];
  })()`);
  assert.deepEqual(args, [
    { o: [{ k: 'first', v: { n: 1 } }, { k: 'nested', v: { o: [{ k: 'second', v: { n: 2 } }], id: 2 } },
          { k: 'toJSON', v: { o: [], id: 0 } }], id: 1 },
    { o: [{ k: 'toJSON', v: { o: [], id: 0 } }], id: 1 },
    { a: [{ n: 5 }], id: 2 },
  ]);
  assert.deepEqual(plain(w.pageGlobal.read), ['first', 'broken', 'second', 'toJSON', 'inherited']);
});

test('what a getter of the page throws from a Date or an array goes back to the caller as it is', () => {
  const { exposed, inPage, calls } = world();
  exposed.add('f');
  assert.equal(inPage(`(() => {
    const mine = new RangeError('mine');
    const list = [1];
    Object.defineProperty(list, 0, { get() { throw mine; } });
    try { f(list); } catch (e) { return e === mine; }
  })()`), true);
  assert.equal(calls.length, 0, 'and nothing is said of the call');
});

test('a __proto__ key is read and left out, and DOM objects and other origins are not read', () => {
  const w = world();
  w.exposed.add('f');
  w.inPage(`class Box extends Node {}; const o = {a: 1}; Object.defineProperty(o, '__proto__', {value: {x: 1}, enumerable: true});
            globalThis.values = [o, new Box(), new Window(), new Document(), {get secret() { throw new Error('read'); }}];`);
  w.foreign.add(w.pageGlobal.values[4]);
  w.inPage('f(...values)');
  assert.deepEqual(plain(w.calls[0].args), [
    { o: [{ k: 'a', v: { n: 1 } }], id: 1 },
    { s: 'ref: <Node>' }, { s: 'ref: <Window>' }, { s: 'ref: <Document>' },
    { o: [], id: 1 },
  ]);
});

test('an answer is made of the page\'s own objects, defined and never assigned', async () => {
  const { exposed, inPage, pageGlobal } = world();
  exposed.add('f');
  inPage(`globalThis.ran = [];
    Object.defineProperty(Object.prototype, 'x', { configurable: true, set() { ran.push('object'); } });
    Object.defineProperty(Array.prototype, 0, { configurable: true, set() { ran.push('array'); } });
    globalThis.got = f();`);
  exposed.deliver(1, { o: [
    { k: 'x', v: 1 },
    { k: 'list', v: { a: [2, { ref: 2 }, { v: 'undefined' }, { v: '-0' }, { v: 'NaN' }, { bi: '7' }], id: 2 } },
    { k: '__proto__', v: { o: [], id: 3 } },
    { k: 'when', v: { d: '1970-01-01T00:00:00.005Z' } },
    { k: 're', v: { r: { p: 'a', f: 'i' } } },
    { k: 'bytes', v: { ta: { b: 'AQL/', k: 'ui8' } } },
    { k: 'buffer', v: { ab: { b: 'AAA=' } } },
    { k: 'failed', v: { e: { n: 'TypeError', m: 'bad', s: 'TypeError: bad\nat x' } } },
  ], id: 1 });
  const value = await pageGlobal.got;
  assert.deepEqual(plain(pageGlobal.ran), []);
  pageGlobal.value = value;
  assert.equal(inPage(`value instanceof Object && value.list instanceof Array && value.when instanceof Date
      && value.re instanceof RegExp && value.bytes instanceof Uint8Array && value.buffer instanceof ArrayBuffer
      && value.failed instanceof Error && Object.getPrototypeOf(value) === Object.prototype`), true);
  assert.equal(value.x, 1);
  assert.equal(value.list[0], 2);
  assert.equal(value.list[1], value.list);
  assert.equal(value.list[2], undefined);
  assert.ok(Object.is(value.list[3], -0));
  assert.ok(Number.isNaN(value.list[4]));
  assert.equal(value.list[5], 7n);
  assert.equal(value.when.getTime(), 5);
  assert.deepEqual([...value.bytes], [1, 2, 255]);
  assert.equal(value.buffer.byteLength, 2);
  assert.deepEqual([value.failed.name, value.failed.message, value.failed.stack], ['TypeError', 'bad', 'TypeError: bad\nat x']);
});

test('an error rejects the call with an Error of the page with that name and message', async () => {
  const { exposed, inPage, pageGlobal } = world();
  exposed.add('f');
  inPage('globalThis.got = f().catch(e => [e instanceof Error, e.name, e.message, Object.getPrototypeOf(e) === Error.prototype]);');
  exposed.deliver(1, undefined, { name: 'TimeoutError', message: 'too long' });
  assert.deepEqual(plain(await pageGlobal.got), [true, 'TimeoutError', 'too long', true]);
});

test('a call is answered once, and a context that is gone has nobody waiting', async () => {
  const { exposed, calls, inPage, pageGlobal } = world();
  exposed.add('f');
  inPage('globalThis.seen = []; f().then(v => seen.push(v)); f().then(v => seen.push(v)); 0');
  exposed.deliver(1, 'one');
  exposed.deliver(1, 'again');
  exposed.deliver(99, 'nobody');
  await new Promise(resolve => setImmediate(resolve));
  exposed.dispose();
  exposed.deliver(2, 'late');
  inPage('f().then(v => seen.push(v)); 0');
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(plain(pageGlobal.seen), ['one']);
  assert.equal(calls.length, 2, 'and a call after that says nothing');
});

test('a removed function leaves the global, an old reference says so, and the name can be given again', () => {
  const { exposed, inPage, calls } = world();
  exposed.add('f');
  inPage('globalThis.old = f;');
  exposed.remove('f');
  assert.equal(inPage("'f' in globalThis"), false);
  assert.equal(inPage('try { old(); } catch (e) { e instanceof Error && e.message }'), 'binding "f" has been removed');
  exposed.add('f');
  assert.equal(inPage('try { old(); } catch (e) { e.message }'), 'binding "f" has been removed');
  inPage('f()');
  assert.equal(calls.length, 1);
  exposed.remove('unknown');
});

test('the runtime hands an answer to the context that asked, ignores one for a context that is gone, and ends the calls of one destroyed', () => {
  const { scope } = world();
  const Runtime = vm.runInContext('Runtime', scope);
  const delivered = [];
  const runtime = { _executionContexts: new Map([['ctx-1', { _exposed: { deliver: (...a) => delivered.push(a) } }], ['ctx-2', {}]]) };
  for (const executionContextId of ['ctx-1', 'ctx-2', 'gone'])
    Runtime.prototype.deliverBindingResult.call(runtime, { executionContextId, seq: 3, result: 'r' });
  assert.deepEqual(plain(delivered), [[3, 'r', null]]);
  assert.match(read('content/Runtime.js'), /destroyExecutionContext\(destroyedContext\) \{\s*destroyedContext\._exposed\?\.dispose\(\);/);
});
