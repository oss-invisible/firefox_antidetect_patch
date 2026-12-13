// What a NetworkRequest answers when the engine asks its callbacks for an interface (nsIInterfaceRequestor.getInterface). It serves three
// (nsIAuthPrompt2, nsIAuthPromptProvider, nsINetworkInterceptController), refuses nsIAuthPrompt, and leaves every other to the callbacks it
// replaced. The engine asks for many interfaces that are none of those at every request, and each answer was up to four `iid.equals`
// calls of XPConnect (two unwrappings each) before the callbacks that replaced it were asked. An ID object of XPConnect has `number`,
// the same string for `Ci.nsIX` and for the argument of the call (js/xpconnect/src/XPCJSID.cpp:121 and 322; JSValue2ID, line 189, takes
// the nsID of either): one read and a table made once. The answers do not change.
//
//   a  served interfaces: the request itself, for three, and the previous callbacks are not asked
//   b  the blocked interface: NS_ERROR_NO_INTERFACE, and the previous callbacks are not asked
//   c  the others: the answer of the previous callbacks, its value and its exception, as it was; NS_ERROR_NO_INTERFACE with none
//   d  no `equals` call for any of them, one read of `number` of the argument, and the table made of one read of each served interface
//
// A request is compared with `assert.ok(a === b)`, never with `assert.equal(a, b)`: the AssertionError of a comparison that fails inspects
// both sides to a depth of 1000 with no limit (node, internal/assert/assertion_error.js, inspectValue), and a request holds the whole
// fake engine: the failure of one comparison took all the memory of the machine instead of saying what failed.
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import { startWorld } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, Ci, Cr, Services } = world;
after(closeAll);

Cr.NS_ERROR_NO_INTERFACE = 0x80004002;

// The ids of the interfaces the request knows, as the engine's IID objects have them, with a count of the reads.
const numbers = {
  nsIAuthPrompt: '{a2f5e1a0-4a43-4a54-a8c2-5b0cf3b3e001}',
  nsIAuthPrompt2: '{651395eb-8612-4876-8ac0-a88d4dce9e1e}',
  nsIAuthPromptProvider: '{129d3bd5-8a3e-4b43-9b5b-5d0c1f9b6b00}',
  nsINetworkInterceptController: '{70d0b8f4-4a52-4fb8-b3b5-0a8a3ab7f7e2}',
};
const tableReads = {};
for (const [name, number] of Object.entries(numbers)) {
  tableReads[name] = 0;
  Object.defineProperty(Ci[name], 'number', { get() { tableReads[name]++; return number; }, configurable: true });
}

let equalsCalls = 0;
let numberReads = 0;
// What a call from the engine brings: an object that is not `Ci.nsIX` (XPCConvert.cpp:150 makes a new ID object) but has its number.
function iid(number) {
  const value = {
    equals(other) { equalsCalls++; return !!other && other.number === number; },
  };
  Object.defineProperty(value, 'number', { get() { numberReads++; return number; } });
  return value;
}

const unserved = Array.from({ length: 12 }, (_, i) => `{0000000${i.toString(16)}-1111-2222-3333-444444444444}`);

// A request on a channel whose callbacks before it are `previous` (null: none).
async function requestWith(previous, label) {
  const page = await newPage(label);
  const channel = engine.newChannel({
    url: `https://site.test/${label}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: { onStartRequest() {}, onDataAvailable() {}, onStopRequest() {} },
  });
  channel.notificationCallbacks = previous;
  Services.obs.notifyObservers(channel, 'http-on-modify-request');
  return channel.notificationCallbacks;   // the request: it replaced the callbacks
}

const thrownBy = fn => {
  try {
    return { value: fn() };
  } catch (e) {
    return { thrown: e };
  }
};

test('a: the three interfaces the request serves are answered with the request, and the callbacks before it are not asked', async () => {
  const asked = [];
  const request = await requestWith({ getInterface: i => { asked.push(i); return 'previous'; } }, 'a');
  equalsCalls = 0;
  for (const name of ['nsIAuthPrompt2', 'nsIAuthPromptProvider', 'nsINetworkInterceptController'])
    assert.ok(request.getInterface(iid(numbers[name])) === request, `${name} is answered with the request`);
  assert.deepEqual(asked, []);
});

test('b: nsIAuthPrompt is refused with NS_ERROR_NO_INTERFACE, and the callbacks before it are not asked', async () => {
  const asked = [];
  const request = await requestWith({ getInterface: i => { asked.push(i); return 'previous'; } }, 'b');
  const answer = thrownBy(() => request.getInterface(iid(numbers.nsIAuthPrompt)));
  assert.equal(answer.thrown, Cr.NS_ERROR_NO_INTERFACE);
  assert.deepEqual(asked, []);
});

test('c: any other interface is the answer of the callbacks before the request, its value or its exception; with none, NS_ERROR_NO_INTERFACE', async () => {
  const boom = new Error('the callbacks before refuse this one');
  const asked = [];
  const previous = {
    getInterface(i) {
      asked.push(i);
      if (i.number === unserved[1])
        throw boom;
      if (i.number === unserved[2])
        throw Cr.NS_ERROR_NO_INTERFACE;
      return { answerFor: i.number };
    },
  };
  const request = await requestWith(previous, 'c');
  const first = iid(unserved[0]);
  assert.deepEqual(request.getInterface(first), { answerFor: unserved[0] });
  assert.equal(asked.at(-1), first, 'asked with the very object the engine gave');
  assert.equal(thrownBy(() => request.getInterface(iid(unserved[1]))).thrown, boom);
  assert.equal(thrownBy(() => request.getInterface(iid(unserved[2]))).thrown, Cr.NS_ERROR_NO_INTERFACE);
  assert.equal(asked.length, 3);

  const alone = await requestWith(null, 'c-alone');
  assert.equal(thrownBy(() => alone.getInterface(iid(unserved[3]))).thrown, Cr.NS_ERROR_NO_INTERFACE);
});

test('d: no equals call for any interface, and nsIX.number is read once for all the calls', async () => {
  const request = await requestWith({ getInterface: () => 'previous' }, 'd');
  equalsCalls = 0;
  numberReads = 0;
  const calls = [];
  for (let round = 0; round < 20; round++) {
    for (const number of unserved)
      calls.push(thrownBy(() => request.getInterface(iid(number))).value);
    for (const name of Object.keys(numbers))
      calls.push(thrownBy(() => request.getInterface(iid(numbers[name]))));
  }
  assert.equal(calls.filter(call => call === 'previous').length, 20 * unserved.length, 'every unserved interface went to the previous callbacks');
  assert.equal(equalsCalls, 0, `${equalsCalls} equals calls for ${calls.length} interfaces`);
  assert.equal(numberReads, calls.length, 'one read of the number of each argument');
  for (const [name, reads] of Object.entries(tableReads))
    assert.ok(reads <= 1, `${name}.number was read ${reads} times: the table is made once`);
});
