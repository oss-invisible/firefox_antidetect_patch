// Every chunk of every response went through the JavaScript of the parent process, on its main thread, in the same task that hands it to
// the page: on ten scripts of 1 MiB the page read it as a longer load than in a retail Firefox. The stream listener of a channel is now the
// traced listener of juggler/bodytee, in C++. The request hears the start and the stop, and at the start of each channel it says once how
// the chunks of that channel go (nsIJugglerTracedListener.route).
//
//   a  the listener on the channel is not the request, and the request has no onDataAvailable
//   b  the channel the request follows goes KEEP, and its body is asked for once, with the folder, the name and the cap of a response
//   c  the channel an internal redirect replaced goes FORWARD, the one that replaced it goes KEEP
//   d  a channel a redirect arrives on that nobody adopted (it is not HTTP) goes FORWARD
//   e  a channel that is none of the request's goes DROP
//   f  a redirect: the traced listener of the new request goes on to the listener the first channel had, not to the one of the request before
//   g  a response no http-on-examine-response told (a service worker) is told at its start, after the listener of the channel had it; a
//      start that failed tells none
//   h  a start: what the listener of the current channel throws, and a body that cannot be asked for, do not reach the channel
//
// The objects are compared with `assert.ok(a === b)`: an AssertionError of assert.equal inspects both whole, and they hold the world.
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { startWorld, eventsOf } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, observer, Services, Ci, PageNetwork, bodyTee, io } = world;
after(closeAll);

const FORWARD = 0, KEEP = 1, DROP = 2;
const INTERNAL = Ci.nsIChannelEventSink.REDIRECT_INTERNAL;
const redirect = (from, to, flags) => [...engine.collectors][0]._onChannelRedirect(from, to, flags);

// A channel of the page; `heard` is what the listener it had is told, as [what, channel].
function newChannel(page, name, listener = {}) {
  const heard = [];
  const channel = engine.newChannel({
    url: `https://site.test/${name}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: {
      onStartRequest: request => { heard.push(['start', request]); listener.onStart?.(); },
      onDataAvailable: request => heard.push(['data', request]),
      onStopRequest: request => heard.push(['stop', request]),
    },
  });
  return { channel, heard, original: channel.listener };
}

// The channel reaches http-on-modify-request: its request, its traced listener, and what the request asks of it.
function followed(it) {
  Services.obs.notifyObservers(it.channel, 'http-on-modify-request');
  engine.offerToInterceptController(it.channel);
  const request = observer._channelToRequest.get(it.channel);
  const traced = it.channel.listener;
  const routes = [];
  const bodies = [];
  const { route, keepBody } = traced;
  if (route) {
    traced.route = mode => { routes.push(mode); route.call(traced, mode); };
    traced.keepBody = (...args) => { bodies.push(args); keepBody.apply(traced, args); };
  }
  return { ...it, request, traced, routes, bodies };
}

const chunk = { data: 'abc', length: 3 };
const countOf = (it, what, channel) => it.heard.filter(([said, of]) => said === what && of === channel).length;

test('a: the request is not the listener of the channel, and takes no chunk', async () => {
  const page = await newPage('a');
  const it = followed(newChannel(page, 'a'));
  assert.ok(it.channel.listener !== it.request, 'the listener of the channel is not the request');
  assert.ok(bodyTee.traced.includes(it.channel.listener), 'it is the traced listener of the service');
  assert.equal(typeof it.request.onDataAvailable, 'undefined', 'the request has nothing to take a chunk with');
  it.traced.onStopRequest(it.channel, 0);
});

test('b: the channel the request follows is kept, and its body is asked for once', async () => {
  const page = await newPage('b');
  const it = followed(newChannel(page, 'b'));
  it.traced.onStartRequest(it.channel);
  it.traced.onDataAvailable(it.channel, chunk, 0, 3);
  it.traced.onDataAvailable(it.channel, chunk, 3, 3);
  it.traced.onStopRequest(it.channel, 0);
  assert.deepEqual(it.routes, [KEEP]);
  assert.equal(it.bodies.length, 1, 'asked for once, at the start');
  assert.deepEqual([...it.bodies[0]], [path.join(io.profile, 'juggler-bodies', page.target.id()), it.request.requestId, 10 * 1024 * 1024]);
  assert.equal(countOf(it, 'data', it.channel), 2);
});

test('c: the replaced channel is forwarded, its replacement is kept', async () => {
  const page = await newPage('c');
  const it = followed(newChannel(page, 'c-old'));
  const fresh = newChannel(page, 'c-fresh').channel;
  fresh.listener = it.traced;
  fresh.notificationCallbacks = it.channel.notificationCallbacks;
  redirect(it.channel, fresh, INTERNAL);
  Services.obs.notifyObservers(fresh, 'http-on-modify-request');
  it.traced.onStartRequest(it.channel);
  it.traced.onDataAvailable(it.channel, chunk, 0, 3);
  assert.deepEqual(it.routes, [FORWARD], 'the replaced channel');
  assert.equal(it.bodies.length, 0, 'its body is not the one of the request');
  it.traced.onStartRequest(fresh);
  it.traced.onDataAvailable(fresh, chunk, 0, 3);
  assert.deepEqual(it.routes, [FORWARD, KEEP], 'then the one that replaced it');
  assert.equal(it.bodies.length, 1);
  it.traced.onStopRequest(fresh, 0);
  assert.equal(countOf(it, 'data', it.channel), 1);
  assert.equal(countOf(it, 'data', fresh), 1, 'the chunks of both reached the listener the channel had');
  assert.equal((await page.pageNetwork.getResponseBody(it.request.requestId)).base64body, Buffer.from('abc').toString('base64'),
      'the body of the request is the one of the replacement alone');
});

test('d: a channel a redirect arrives on that nobody adopts is forwarded', async () => {
  const page = await newPage('d');
  const it = followed(newChannel(page, 'd'));
  it.traced.onStartRequest(it.channel);
  const resource = { name: 'moz-extension:' };     // not an nsIHttpChannel
  redirect(it.channel, resource, 0);
  it.traced.onStartRequest(resource);
  it.traced.onDataAvailable(resource, chunk, 0, 3);
  assert.deepEqual(it.routes, [KEEP, FORWARD]);
  assert.equal(it.bodies.length, 1, 'no body is asked for it');
  it.traced.onStopRequest(resource, 0);
  assert.deepEqual(['start', 'data', 'stop'].map(what => countOf(it, what, resource)), [1, 1, 1], 'all it says reaches the listener');
});

test('e: a channel that is none of the request\'s is dropped', async () => {
  const page = await newPage('e');
  const it = followed(newChannel(page, 'e'));
  it.traced.onStartRequest(it.channel);
  const stranger = { name: 'data:' };
  it.traced.onStartRequest(stranger);
  it.traced.onDataAvailable(stranger, chunk, 0, 3);
  it.traced.onStopRequest(stranger, 0);
  assert.deepEqual(it.routes, [KEEP, DROP]);
  assert.deepEqual(['start', 'data', 'stop'].map(what => countOf(it, what, stranger)), [0, 0, 0], 'nothing it says reaches the listener');
  it.traced.onStopRequest(it.channel, 0);
});

test('f: after a redirect the traced listener goes on to the listener the first channel had', async () => {
  const page = await newPage('f');
  const first = followed(newChannel(page, 'f-1'));
  const second = newChannel(page, 'f-2');
  second.channel.listener = first.traced;          // the engine: the new channel inherits the listener
  redirect(first.channel, second.channel, 0);
  const next = followed(second);
  assert.ok(next.traced !== first.traced, 'the new request has a traced listener of its own');
  assert.ok(next.traced.originalListener === first.original, 'which goes on to the listener the first channel had');
  next.traced.onStartRequest(next.channel);
  next.traced.onDataAvailable(next.channel, chunk, 0, 3);
  next.traced.onStopRequest(next.channel, 0);
  assert.deepEqual(['start', 'data', 'stop'].map(what => countOf(first, what, next.channel)), [1, 1, 1], 'each once');
  assert.deepEqual(first.routes, [], 'the request before is not gone through');
});

test('g: a response nobody told is told at its start, after the listener of the channel; a start that failed tells none', async () => {
  const page = await newPage('g');
  const responses = () => eventsOf(page, PageNetwork.Events.Response).length;
  let before;
  const it = followed(newChannel(page, 'g', { onStart: () => { before = responses(); } }));
  it.traced.onStartRequest(it.channel);
  assert.equal(before, 0, 'the listener of the channel has the start first');
  assert.equal(responses(), 1, 'the response is told before any chunk');
  it.traced.onDataAvailable(it.channel, chunk, 0, 3);
  it.traced.onStopRequest(it.channel, 0);
  assert.equal(responses(), 1, 'and told once');

  const failed = followed(newChannel(page, 'g-failed'));
  failed.channel.status = 0x804b000d;              // NS_ERROR_CONNECTION_REFUSED
  failed.traced.onStartRequest(failed.channel);
  failed.traced.onStopRequest(failed.channel, 0x804b000d);
  assert.equal(responses(), 1, 'a channel that failed has no response');
});

test('h: neither the listener of the current channel nor a body that cannot be asked for makes the start throw', async () => {
  const page = await newPage('h');
  const it = followed(newChannel(page, 'h', { onStart: () => { throw new Error('NS_ERROR_FAILURE'); } }));
  bodyTee.hooks.keepBody = () => { throw new Error('NS_ERROR_NOT_AVAILABLE'); };
  try {
    assert.doesNotThrow(() => it.traced.onStartRequest(it.channel));
  } finally {
    delete bodyTee.hooks.keepBody;
  }
  it.traced.onDataAvailable(it.channel, chunk, 0, 3);
  it.traced.onStopRequest(it.channel, 0);
  assert.equal(countOf(it, 'data', it.channel), 1, 'the page has its bytes');
  const body = await page.pageNetwork.getResponseBody(it.request.requestId);
  assert.equal(body.evicted, true, 'the body is answered as evicted, never as an empty one');
});
