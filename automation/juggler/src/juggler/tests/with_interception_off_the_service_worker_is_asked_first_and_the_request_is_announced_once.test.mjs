// A request asks nsINetworkInterceptController.shouldPrepareForIntercept (NetworkRequest.shouldPrepareForIntercept) before it goes to
// the network. With the client's interception off, the controller of the callbacks before it (a service worker's) is asked FIRST and its
// answer is followed as it was: a service worker goes on intercepting. Only when it says no (or there is none, or the context blocks
// service workers) is the request announced, once, `requestWillBeSent`, and the answer is no. That path reads nothing more from the
// channel than the announcement needs (its load info is the one read when the request was seen).
//
//   a  the service worker says no: it is asked once, before the event, and the request is announced once, not intercepted
//   b  the service worker says yes: its yes is the answer, nothing is announced, and the interception goes to it
//   c  no controller before the request, or a context that blocks service workers: nobody is asked, the request is announced once
//   d  a channel that is not the request's: the controller is asked, and nothing is announced
//   e  the call itself reads no load info and no id from the channel
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import { startWorld, countReads, eventsOf } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, Ci, Services, PageNetwork } = world;
after(closeAll);

// A page, and a request on a channel whose callbacks before it are `previous`.
async function requestWith(label, previous) {
  const page = await newPage(label);
  const channel = engine.newChannel({
    url: `https://site.test/${label}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: { onStartRequest() {}, onDataAvailable() {}, onStopRequest() {} },
  });
  channel.notificationCallbacks = previous;
  const reads = countReads(channel);
  Services.obs.notifyObservers(channel, 'http-on-modify-request');
  return { page, channel, reads, request: channel.notificationCallbacks };
}

// The callbacks of a channel that has a service worker: it answers `answer` and says what had been announced when it was asked.
function withServiceWorker(page, answer) {
  const log = { asked: [], announcedWhenAsked: [], intercepted: [] };
  const controller = {
    shouldPrepareForIntercept(uri, channel) {
      log.asked.push([uri, channel]);
      log.announcedWhenAsked.push(eventsOf(page, PageNetwork.Events.Request).length);
      return answer;
    },
    channelIntercepted(intercepted) { log.intercepted.push(intercepted); },
  };
  return { log, controller };
}

// previous callbacks that give `controller` for nsINetworkInterceptController, as the engine's do, and refuse the rest.
const callbacksOf = controller => ({
  getInterface(iid) {
    if (iid === Ci.nsINetworkInterceptController && controller)
      return controller;
    throw 0x80004002;
  },
});

test('a: a service worker that says no is asked once, before the event, and the request is announced once, not intercepted', async () => {
  const holder = {};
  const previous = callbacksOf({ shouldPrepareForIntercept: (...args) => holder.sw.controller.shouldPrepareForIntercept(...args) });
  const context = await requestWith('a', previous);
  holder.sw = withServiceWorker(context.page, false);
  const { page, channel, request } = context;
  assert.equal(request.shouldPrepareForIntercept(channel.URI, channel), false);
  assert.equal(holder.sw.log.asked.length, 1);
  assert.deepEqual(holder.sw.log.asked[0], [channel.URI, channel]);
  assert.deepEqual(holder.sw.log.announcedWhenAsked, [0], 'it is asked before the request is announced');
  const announced = eventsOf(page, PageNetwork.Events.Request);
  assert.equal(announced.length, 1);
  assert.equal(announced[0].isIntercepted, false);
  assert.equal(announced[0].url, 'https://site.test/a');
});

test('b: a service worker that says yes keeps the interception: the answer is yes, nothing is announced, and it gets the intercepted channel', async () => {
  const holder = {};
  const previous = callbacksOf({
    shouldPrepareForIntercept: (...args) => holder.sw.controller.shouldPrepareForIntercept(...args),
    channelIntercepted: intercepted => holder.sw.controller.channelIntercepted(intercepted),
  });
  const context = await requestWith('b', previous);
  holder.sw = withServiceWorker(context.page, true);
  const { page, channel, request } = context;
  assert.equal(request.shouldPrepareForIntercept(channel.URI, channel), true);
  assert.equal(holder.sw.log.asked.length, 1);
  assert.equal(eventsOf(page, PageNetwork.Events.Request).length, 0, 'the service worker answers the request, it is not announced here');
  const intercepted = {
    QueryInterface() { return this; },
    interceptAfterServiceWorkerResets() { this.reset = true; },
  };
  request.channelIntercepted(intercepted);
  assert.deepEqual(holder.sw.log.intercepted, [intercepted]);
  assert.equal(intercepted.reset, true);
  assert.equal(eventsOf(page, PageNetwork.Events.Request).length, 0);
});

test('c: with no controller before the request, or a context that blocks service workers, nobody is asked and the request is announced once', async () => {
  const none = await requestWith('c-none', callbacksOf(null));
  assert.equal(none.request.shouldPrepareForIntercept(none.channel.URI, none.channel), false);
  assert.equal(eventsOf(none.page, PageNetwork.Events.Request).length, 1);

  const holder = {};
  const blockedCallbacks = callbacksOf({ shouldPrepareForIntercept: (...args) => holder.sw.controller.shouldPrepareForIntercept(...args) });
  const blocked = await requestWith('c-blocked', blockedCallbacks);
  holder.sw = withServiceWorker(blocked.page, true);
  blocked.page.context.serviceWorkersBlocked = true;
  assert.equal(blocked.request.shouldPrepareForIntercept(blocked.channel.URI, blocked.channel), false);
  assert.equal(holder.sw.log.asked.length, 0, 'a context that blocks service workers does not ask the controller');
  assert.equal(eventsOf(blocked.page, PageNetwork.Events.Request).length, 1);
});

test('d: a channel that is not the request\'s is asked about and announces nothing', async () => {
  const holder = {};
  const previous = callbacksOf({ shouldPrepareForIntercept: (...args) => holder.sw.controller.shouldPrepareForIntercept(...args) });
  const context = await requestWith('d', previous);
  holder.sw = withServiceWorker(context.page, false);
  const stranger = { URI: { spec: 'https://site.test/stranger' } };
  assert.equal(context.request.shouldPrepareForIntercept(stranger.URI, stranger), false);
  assert.equal(holder.sw.log.asked.length, 1);
  assert.equal(eventsOf(context.page, PageNetwork.Events.Request).length, 0);
});

test('e: the call that announces the request reads no load info and no id from the channel', async () => {
  const context = await requestWith('e', callbacksOf(null));
  const before = { ...context.reads };
  assert.equal(context.request.shouldPrepareForIntercept(context.channel.URI, context.channel), false);
  assert.equal(eventsOf(context.page, PageNetwork.Events.Request).length, 1);
  assert.deepEqual(context.reads, before, 'reads of the channel during shouldPrepareForIntercept');
});
