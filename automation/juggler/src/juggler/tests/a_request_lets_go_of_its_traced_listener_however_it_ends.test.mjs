// The stream listener of a channel is the traced listener of juggler/bodytee, in C++. It holds the request (its observer) with a strong
// reference and the request holds it: neither side is seen by the cycle collector, so a request that keeps it after its end is never
// freed, with the listener of the page behind it, one for every request of a browser that lives for days. The channel itself goes on owning
// the listener for as long as it runs; the request lets go of it at its end, whichever way it ends (NetworkRequest._ended). The copy of a
// body that was not stored is given up at the same moment, so that its file does not stay.
//
//   a  it finished: the copy was taken once, and is not given up
//   b  it failed
//   c  a redirect another request adopted
//   d  its page closed, while the channel goes on: the chunks still reach the page's listener, and nothing is written
//   e  an internal redirect replaced its channel, and the replaced one was cancelled before the replacement started
//   f  the engine says the channel stopped (http-on-stop-request) and the listener heard no stop
//
// The objects are compared with `assert.ok(a === b)`: an AssertionError of assert.equal inspects both whole, and they hold the world.
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { startWorld } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, observer, Services, Ci, Cr, bodyTee, io } = world;
after(closeAll);

const ABORTED = 0x804b0002;
Cr.NS_BINDING_ABORTED = ABORTED;

function newChannel(page, name) {
  const channel = engine.newChannel({
    url: `https://site.test/${name}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: { onStartRequest() {}, onDataAvailable() { this.chunks = (this.chunks || 0) + 1; }, onStopRequest() {} },
  });
  return channel;
}

// A request of the page whose response started and gave two chunks. `taken` and `givenUp` count what it asked of the traced listener.
function running(page, name) {
  const channel = newChannel(page, name);
  const original = channel.listener;
  Services.obs.notifyObservers(channel, 'http-on-modify-request');
  const request = observer._channelToRequest.get(channel);
  const traced = channel.listener;
  assert.ok(bodyTee.traced.includes(traced), 'the listener of the channel is the traced listener of the service');
  const asked = { taken: 0, givenUp: 0 };
  const { takeBody, giveUpBody } = traced;
  traced.takeBody = () => { asked.taken++; return takeBody.call(traced); };
  traced.giveUpBody = () => { asked.givenUp++; return giveUpBody.call(traced); };
  engine.offerToInterceptController(channel);
  traced.onStartRequest(channel);
  traced.onDataAvailable(channel, { data: 'abcde', length: 5 }, 0, 5);
  traced.onDataAvailable(channel, { data: 'fghij', length: 5 }, 5, 5);
  assert.ok(holds(request, traced), 'a request that is running holds its traced listener');
  const { copy } = bodyTee.opened.find(handle => handle.copy.path.endsWith(request.requestId));
  return { channel, original, request, traced, asked, copy };
}

const holds = (request, traced) => Object.values(request).includes(traced);

async function assertLetGoWithNoBody({ request, traced, asked, copy }) {
  assert.ok(!holds(request, traced), 'the request that ended does not hold the traced listener');
  assert.deepEqual(asked, { taken: 0, givenUp: 1 }, 'the body was given up, once, and not taken');
  await io.whenIdle();
  assert.equal(fs.existsSync(copy.path), false, 'and its file is gone');
}

test('a: a request that finished', async () => {
  const page = await newPage('a');
  const it = running(page, 'finished');
  it.traced.onStopRequest(it.channel, 0);
  assert.ok(!holds(it.request, it.traced), 'the request that ended does not hold the traced listener');
  Services.obs.notifyObservers(it.channel, 'http-on-stop-request');
  it.traced.onStopRequest(it.channel, 0);
  assert.deepEqual(it.asked, { taken: 1, givenUp: 0 }, 'the body was taken once, whatever stop comes after, and is not given up');
  assert.equal((await page.pageNetwork.getResponseBody(it.request.requestId)).base64body, Buffer.from('abcdefghij').toString('base64'));
});

test('b: a request that failed', async () => {
  const page = await newPage('b');
  const it = running(page, 'failed');
  it.traced.onStopRequest(it.channel, ABORTED);
  await assertLetGoWithNoBody(it);
});

test('c: a redirect another request adopted', async () => {
  const page = await newPage('c');
  const it = running(page, 'hop-1');
  const next = newChannel(page, 'hop-2');
  next.listener = it.traced;                       // the engine: the new channel inherits the listener
  [...engine.collectors][0]._onChannelRedirect(it.channel, next, 0);
  Services.obs.notifyObservers(next, 'http-on-modify-request');
  await assertLetGoWithNoBody(it);
});

test('d: a page that closed, while the channel goes on', async () => {
  const page = await newPage('d');
  const it = running(page, 'page-closed');
  page.target.close();
  await assertLetGoWithNoBody(it);
  it.traced.onDataAvailable(it.channel, { data: 'klmno', length: 5 }, 10, 5);
  it.traced.onStopRequest(it.channel, 0);
  assert.equal(it.original.chunks, 3, 'the chunks go on to the listener the channel had');
  assert.ok(!holds(it.request, it.traced), 'a stop after the end brings nothing back');
  await io.whenIdle();
  assert.equal(fs.existsSync(it.copy.path), false, 'and no file is made again');
});

test('e: a channel an internal redirect replaced, cancelled before the replacement started', async () => {
  const page = await newPage('e');
  const it = running(page, 'replaced');
  const fresh = newChannel(page, 'replacement');
  fresh.listener = it.traced;
  [...engine.collectors][0]._onChannelRedirect(it.channel, fresh, Ci.nsIChannelEventSink.REDIRECT_INTERNAL);
  assert.ok(holds(it.request, it.traced), 'the request goes on, on the new channel');
  it.traced.onStopRequest(it.channel, ABORTED);
  await assertLetGoWithNoBody(it);
});

test('f: a channel whose stop the listener never heard', async () => {
  const page = await newPage('f');
  const it = running(page, 'no-stop');
  it.channel.status = ABORTED;
  Services.obs.notifyObservers(it.channel, 'http-on-stop-request');
  await assertLetGoWithNoBody(it);
});
