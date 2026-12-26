// A synthesized answer with an error status and no body, loaded the way the parent process loads NetworkObserver.js, with the
// real Helper.
//
// A route (or a service worker) that answers 4xx or 5xx with `content-length: 0` and no body, as a `route.fulfill(response=...)`
// of a server that sends it does, is refused by the engine before any byte (nsURILoader,
// browser.http.blank_page_with_error_response.enabled false, as retail): the request stops with NS_ERROR_NET_EMPTY_RESPONSE or
// NS_ERROR_NET_ERROR_RESPONSE. A synthesized response is told from its first datum or its clean stop, so it was never told:
// the client had a failed request and no response, and `page.goto` raised where Playwright returns the response.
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

const Cr = { NS_BINDING_ABORTED: 0x804b0002, NS_ERROR_FAILURE: 0x80004005,
             NS_ERROR_NET_ERROR_RESPONSE: 0x804b0023, NS_ERROR_NET_EMPTY_RESPONSE: 0x804b0024 };
const Ci = { nsITransportSecurityInfo: { TLS_VERSION_1: 1, TLS_VERSION_1_1: 2, TLS_VERSION_1_2: 3, TLS_VERSION_1_3: 4 } };

class EventEmitter {
  on() {}
  off() {}
  once() {}
  emit() {}
}

const { Helper } = load('Helper.js', {
  Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } },
  Ci, Cr,
  ChromeUtils: { importESModule: () => ({ EventEmitter }) },
}, ['Helper']);

const { NetworkRequest } = load('NetworkObserver.js', {
  Components: { classes: {}, interfaces: Ci, utils: {}, results: Cr, manager: {},
                Constructor: () => function () {} },
  ChromeUtils: { importESModule: () => ({ Helper, NetUtil: {}, ChannelEventSinkFactory: {}, newProxyInfoFor: () => null }) },
  Services: {},
  dump: () => {},
}, ['NetworkRequest']);

// What the client is told of the request when its channel stops with `status`.
function stopped(who, status) {
  const told = [];
  const channel = {};
  const request = Object.create(NetworkRequest.prototype);
  Object.assign(request, { requestId: '7', httpChannel: channel, _originalListener: { onStopRequest() {} } }, who);
  request._sendOnResponse = () => told.push('response');
  request._sendOnRequestFailed = () => told.push('failed');
  request.onStopRequest(channel, status);
  return told;
}

const REFUSED = [['a 4xx', Cr.NS_ERROR_NET_EMPTY_RESPONSE], ['a 5xx', Cr.NS_ERROR_NET_ERROR_RESPONSE]];

for (const [name, status] of REFUSED) {
  for (const [whose, who] of [['a route', { _fulfilled: true }], ['a service worker', { _fulfilledByServiceWorker: true }]]) {
    test(`${name} with no body from ${whose} is told before it fails`, () => {
      assert.deepEqual(stopped(who, status), ['response', 'failed']);
    });
  }
  test(`${name} with no body from the network was told when it arrived`, () => {
    assert.deepEqual(stopped({}, status), ['failed']);
  });
}

test('a synthesized answer stopped for anything else says no response', () => {
  assert.deepEqual(stopped({ _fulfilled: true }, Cr.NS_BINDING_ABORTED), ['failed']);
});
