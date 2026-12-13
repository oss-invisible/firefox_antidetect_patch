// The two causes a request event carries (`cause`, `internalCause`) are the names of the constants of nsIContentPolicy, found by value.
// The walk over the interface (`for (key in Ci.nsIContentPolicy)`) was made twice for every request, on the main thread of the parent
// process, which a page reads as a longer load. The names are listed once, at the first use, and looked up by value after that.
//
//   a  however many requests come, the constants are enumerated at most once
//   b  the name of every value is the one the walk gave: the first name of a value that has two, TYPE_OTHER for a value no name has
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import { startWorld, countReads, eventsOf } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, Ci, Services, PageNetwork } = world;
after(closeAll);

// nsIContentPolicy as XPConnect enumerates it: the constants (with a value that two names have: DATAREQUEST and XMLHTTPREQUEST), then
// what an IID object has on its prototype (`name`, `number`, `equals`, `toString`: XPCJSID.cpp:117-137 defines them enumerable).
const constants = {
  TYPE_INVALID: 0, TYPE_OTHER: 1, TYPE_SCRIPT: 2, TYPE_IMAGE: 3, TYPE_STYLESHEET: 4, TYPE_OBJECT: 5, TYPE_DOCUMENT: 6, TYPE_SUBDOCUMENT: 7,
  TYPE_PING: 10, TYPE_DATAREQUEST: 11, TYPE_XMLHTTPREQUEST: 11, TYPE_FETCH: 12, TYPE_MEDIA: 15, TYPE_WEBSOCKET: 16,
  TYPE_INTERNAL_SERVICE_WORKER: 26, TYPE_SPECULATIVE: 28,
  name: 'nsIContentPolicy', number: '{caf5b7f8-3f4f-4d5d-8f0c-a5b2f9d4a0e1}', equals() {}, toString() { return 'nsIContentPolicy'; },
};

// What the walk this replaces answered (the code of e2219697d4, as it was), over the same object.
function oldWalk(value) {
  for (let key in constants) {
    if (constants[key] === value)
      return key;
  }
  return 'TYPE_OTHER';
}

let enumerations = 0;
Ci.nsIContentPolicy = new Proxy(constants, {
  ownKeys(target) { enumerations++; return Reflect.ownKeys(target); },
});

// One request of the page that reaches the client's `requestWillBeSent`, with the two types its load info carries.
function request(page, name, external, internal) {
  const channel = engine.newChannel({
    url: `https://site.test/${name}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: { onStartRequest() {}, onDataAvailable() {}, onStopRequest() {} },
  });
  countReads(channel, { externalContentPolicyType: external, internalContentPolicyType: internal });
  Services.obs.notifyObservers(channel, 'http-on-modify-request');
  engine.offerToInterceptController(channel);
  channel.listener.onStopRequest(channel, 0);
  Services.obs.notifyObservers(channel, 'http-on-stop-request');
}

test('a: the constants of nsIContentPolicy are enumerated at most once, however many requests come', async () => {
  const page = await newPage('a');
  enumerations = 0;
  for (let i = 0; i < 25; i++)
    request(page, `many-${i}`, 2 + (i % 3), 3 + (i % 5));
  const announced = eventsOf(page, PageNetwork.Events.Request);
  assert.equal(announced.length, 25, 'every request was announced');
  assert.ok(enumerations <= 1, `the interface was walked ${enumerations} times for 25 requests (two causes each)`);
});

test('b: the name of every value is what the walk gave: the first name of a value that two names have, TYPE_OTHER for the others', async () => {
  const page = await newPage('b');
  const values = [1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 15, 16, 26, 28, 999, -1, 1.5, '11', 'TYPE_SCRIPT', true, {}, 'nsIContentPolicy',
    constants.number, null];
  for (const [index, value] of values.entries())
    request(page, `value-${index}`, value, 4);
  const announced = eventsOf(page, PageNetwork.Events.Request).filter(event => event.url.includes('/value-'));
  assert.equal(announced.length, values.length);
  for (const [index, value] of values.entries()) {
    // `loadInfo.externalContentPolicyType || TYPE_OTHER`: a falsy type is TYPE_OTHER before the names are asked.
    const wanted = oldWalk(value || constants.TYPE_OTHER);
    assert.equal(announced[index].cause, wanted, `cause of ${String(value)}`);
    assert.equal(announced[index].internalCause, 'TYPE_STYLESHEET', 'internalCause of 4');
  }
  assert.equal(oldWalk(11), 'TYPE_DATAREQUEST', 'the first name of a value that has two');
  assert.equal(announced[values.indexOf(11)].cause, 'TYPE_DATAREQUEST');
  assert.equal(announced[values.indexOf(999)].cause, 'TYPE_OTHER');
});
