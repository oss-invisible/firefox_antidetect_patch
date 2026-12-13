// What NetworkObserver.js reads from a channel for a request, on the main thread of the parent process: the load info, its
// `originAttributes` (a new object of the engine at every read) and the channel id. They were read at http-on-modify-request, again by
// the constructor of the request, again when the request was announced, and the id again when the request ended and at the stop of the
// channel: three reads of the load info, two of the attributes, four or five of the id. Now each is read once per request and channel, and
// kept until the request follows another channel or ends.
//
//   a  a plain request: the load info, its attributes and the id of its channel are read once, from the request's announcement to its stop
//   b  an internal redirect (a service worker, an interception that resumes): each of them is read once from the old channel and once from
//      the new one, and the event the new channel brings carries the NEW channel's types and url
//   c  a redirect another request adopts: the old channel is read once of each, the new one once of the load info and its attributes, and
//      three times of its id (the redirect that expects it, its own modify-request, and the end of the request that hands it over, which
//      names the channel it was handing over)
//   d  an ended request holds neither the load info nor a channel
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import { startWorld, countReads, eventsOf } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, Ci, Services, PageNetwork, observer } = world;
after(closeAll);

const SCRIPT = 2;
const IMAGE = 3;
const STYLESHEET = 4;
Ci.nsIContentPolicy.TYPE_SCRIPT = SCRIPT;
Ci.nsIContentPolicy.TYPE_IMAGE = IMAGE;
Ci.nsIContentPolicy.TYPE_STYLESHEET = STYLESHEET;

const redirectSink = () => [...engine.collectors][0];

function channelOf(page, name, types) {
  const channel = engine.newChannel({
    url: `https://site.test/${name}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: { onStartRequest() {}, onDataAvailable() {}, onStopRequest() {} },
  });
  const id = String(channel.channelId);   // before the reads are counted: the test's own read is not the product's
  return { channel, id, reads: countReads(channel, types) };
}

test('a: a plain request reads the load info, its attributes and the id of its channel once, until the channel stops', async () => {
  const page = await newPage('a');
  const { channel, id, reads } = channelOf(page, 'plain', { externalContentPolicyType: SCRIPT, internalContentPolicyType: IMAGE });
  Services.obs.notifyObservers(channel, 'http-on-modify-request');
  engine.offerToInterceptController(channel);                      // the request is announced
  Services.obs.notifyObservers(channel, 'http-on-examine-response');
  channel.listener.onStartRequest(channel);
  channel.listener.onStopRequest(channel, 0);                      // the request ends
  Services.obs.notifyObservers(channel, 'http-on-stop-request');   // and the engine says the channel stopped
  const [announced] = eventsOf(page, PageNetwork.Events.Request);
  assert.equal(announced.cause, 'TYPE_SCRIPT');
  assert.equal(announced.internalCause, 'TYPE_IMAGE');
  assert.equal(announced.requestId, id);
  assert.equal(eventsOf(page, PageNetwork.Events.RequestFinished).length, 1);
  assert.deepEqual(reads, { loadInfo: 1, originAttributes: 1, channelId: 1 });
});

test('b: after an internal redirect the request follows the new channel, whose load info and id are read once, and the event is the new one\'s', async () => {
  const page = await newPage('b');
  const old = channelOf(page, 'old', { externalContentPolicyType: SCRIPT, internalContentPolicyType: SCRIPT });
  const fresh = channelOf(page, 'fresh', { externalContentPolicyType: IMAGE, internalContentPolicyType: STYLESHEET });
  Services.obs.notifyObservers(old.channel, 'http-on-modify-request');
  const request = observer._channelToRequest.get(old.channel);
  assert.ok(request, 'the request follows the old channel');
  // The engine: an internal redirect inherits the callbacks and the listener, and the new channel reaches http-on-modify-request.
  fresh.channel.notificationCallbacks = old.channel.notificationCallbacks;
  fresh.channel.listener = old.channel.listener;
  redirectSink()._onChannelRedirect(old.channel, fresh.channel, Ci.nsIChannelEventSink.REDIRECT_INTERNAL);
  Services.obs.notifyObservers(fresh.channel, 'http-on-modify-request');
  assert.equal(eventsOf(page, PageNetwork.Events.Request).length, 0, 'not announced yet');
  engine.offerToInterceptController(fresh.channel);

  const [announced] = eventsOf(page, PageNetwork.Events.Request);
  assert.equal(announced.url, 'https://site.test/fresh', 'the url is the new channel\'s');
  assert.equal(announced.cause, 'TYPE_IMAGE', 'the cause comes from the load info of the new channel');
  assert.equal(announced.internalCause, 'TYPE_STYLESHEET');
  assert.equal(announced.requestId, old.id, 'the request keeps the id it was announced with');

  fresh.channel.listener.onStopRequest(fresh.channel, 0);
  Services.obs.notifyObservers(fresh.channel, 'http-on-stop-request');
  Services.obs.notifyObservers(old.channel, 'http-on-stop-request');
  assert.equal(eventsOf(page, PageNetwork.Events.RequestFinished).length, 1);
  assert.deepEqual(old.reads, { loadInfo: 1, originAttributes: 1, channelId: 1 }, 'the old channel');
  assert.deepEqual(fresh.reads, { loadInfo: 1, originAttributes: 1, channelId: 1 }, 'the new channel');
});

test('b2: a replacement that says something before its modify-request is read from the new channel too', async () => {
  const page = await newPage('b2');
  const old = channelOf(page, 'old-b2', { externalContentPolicyType: SCRIPT, internalContentPolicyType: SCRIPT });
  const fresh = channelOf(page, 'fresh-b2', { externalContentPolicyType: STYLESHEET, internalContentPolicyType: IMAGE });
  Services.obs.notifyObservers(old.channel, 'http-on-modify-request');
  fresh.channel.notificationCallbacks = old.channel.notificationCallbacks;
  fresh.channel.listener = old.channel.listener;
  redirectSink()._onChannelRedirect(old.channel, fresh.channel, Ci.nsIChannelEventSink.REDIRECT_INTERNAL);
  fresh.channel.listener.onStartRequest(fresh.channel);            // the stream starts on the replacement first: the request is announced from it
  const [announced] = eventsOf(page, PageNetwork.Events.Request);
  assert.equal(announced.url, 'https://site.test/fresh-b2');
  assert.equal(announced.cause, 'TYPE_STYLESHEET');
  assert.equal(announced.internalCause, 'TYPE_IMAGE');
  fresh.channel.listener.onStopRequest(fresh.channel, 0);
});

test('c: a redirect another request adopts: the old channel is read once, the new one once, and its id at the three places that need it', async () => {
  const page = await newPage('c');
  const first = channelOf(page, 'hop-1', { externalContentPolicyType: SCRIPT, internalContentPolicyType: SCRIPT });
  const second = channelOf(page, 'hop-2', { externalContentPolicyType: IMAGE, internalContentPolicyType: IMAGE });
  Services.obs.notifyObservers(first.channel, 'http-on-modify-request');
  engine.offerToInterceptController(first.channel);
  redirectSink()._onChannelRedirect(first.channel, second.channel, 0);   // a 302: another request follows the new channel
  second.channel.listener = first.channel.listener;
  Services.obs.notifyObservers(second.channel, 'http-on-modify-request');
  second.channel.listener.onStopRequest(second.channel, 0);
  Services.obs.notifyObservers(second.channel, 'http-on-stop-request');
  Services.obs.notifyObservers(first.channel, 'http-on-stop-request');
  const announced = eventsOf(page, PageNetwork.Events.Request);
  assert.deepEqual(announced.map(event => [event.url, event.cause, event.redirectedFrom]), [
    ['https://site.test/hop-1', 'TYPE_SCRIPT', undefined],
    ['https://site.test/hop-2', 'TYPE_IMAGE', first.id],
  ]);
  assert.equal(eventsOf(page, PageNetwork.Events.RequestFinished).length, 2);
  assert.deepEqual(first.reads, { loadInfo: 1, originAttributes: 1, channelId: 1 }, 'the channel that was redirected');
  assert.deepEqual(second.reads, { loadInfo: 1, originAttributes: 1, channelId: 3 }, 'the channel it arrived on');
});

test('d: a request that ended holds neither a load info nor a channel', async () => {
  const page = await newPage('d');
  const old = channelOf(page, 'old-d', { externalContentPolicyType: SCRIPT, internalContentPolicyType: SCRIPT });
  const fresh = channelOf(page, 'fresh-d', { externalContentPolicyType: IMAGE, internalContentPolicyType: IMAGE });
  Services.obs.notifyObservers(old.channel, 'http-on-modify-request');
  const request = observer._channelToRequest.get(old.channel);
  fresh.channel.notificationCallbacks = old.channel.notificationCallbacks;
  fresh.channel.listener = old.channel.listener;
  redirectSink()._onChannelRedirect(old.channel, fresh.channel, Ci.nsIChannelEventSink.REDIRECT_INTERNAL);
  Services.obs.notifyObservers(fresh.channel, 'http-on-modify-request');
  engine.offerToInterceptController(fresh.channel);
  const held = [old.channel.loadInfo, fresh.channel.loadInfo, old.channel, fresh.channel];
  fresh.channel.listener.onStopRequest(fresh.channel, 0);
  for (const [name, value] of Object.entries(request))
    assert.ok(!held.includes(value), `the ended request still holds a channel or a load info in ${name}`);
  assert.equal(observer._channelToRequest.size, 0);
});
