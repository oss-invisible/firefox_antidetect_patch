// A request the browser makes for a page carries the page's origin attributes.
//
// A real run of WebAuthnRelatedOriginFetcher, with our lines, over stand-ins for XMLHttpRequest and
// the window of the page; the attributes are read from the request as it is when it is sent. Then the
// real BrowserContext, which writes for the engine the user agent and the offline state of a context.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { load as loadJuggler } from './_engine.mjs';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8').replaceAll('\r\n', '\n');
const DIR = 'dom/webauthn/';
const FETCHER = DIR + 'WebAuthnRelatedOriginFetcher.sys.mjs';
const HELPER = DIR + 'StealthRelatedOriginContext.sys.mjs';
const helper = await import(pathToFileURL(path.join(TREE, HELPER)).href);

// The fetcher as it is in the tree, with its imports given by the caller.
function load(XMLHttpRequest) {
  const source = read(FETCHER).replace(/^import .*\n/gm, '').replace(/^export class /m, 'class ');
  const given = {
    XMLHttpRequest,
    AppConstants: { platform: 'win' },
    ChromeUtils: { defineESModuleGetters() {}, generateQI: () => () => {} },
    Services: { eTLD: { getBaseDomainFromHost: host => host } },
    Ci: {}, Cr: {}, Components: {},
    ...helper,
  };
  return new Function(...Object.keys(given), source + '\nreturn WebAuthnRelatedOriginFetcher;')(...Object.values(given));
}

function network() {
  const sent = [];
  class Request {
    constructor() { this.listeners = {}; this.channel = {}; this.open_ = false; this.attributes = undefined; }
    open(method, url) { this.url = url; this.open_ = true; }
    setRequestHeader() {}
    setOriginAttributes(attributes) {
      assert.ok(this.open_, 'the attributes are set between open() and send()');
      this.attributes = attributes;
    }
    addEventListener(type, listener) { this.listeners[type] = listener; }
    getResponseHeader() { return 'application/json'; }
    abort() {}
    send() {
      this.open_ = false;
      sent.push({ url: this.url, attributes: this.attributes });
      this.status = 200;
      this.responseText = JSON.stringify({ origins: ['https://page.a.test'] });
      queueMicrotask(() => this.listeners.load());
    }
  }
  return { sent, Request };
}

const page = userContextId => ({
  documentPrincipal: { originNoSuffix: 'https://page.a.test', host: 'page.a.test', originAttributes: { userContextId } },
});

function check(Fetcher, manager) {
  return new Promise(resolve => new Fetcher().checkRelatedOriginRequest(manager, 'rp.b.test', false, false, {
    resolved: () => resolve('resolved'), rejected: () => resolve('rejected'), userCancel: () => resolve('cancelled'),
  }));
}

test("a request the browser makes for a page carries the page's origin attributes", async () => {
  const { sent, Request } = network();
  const Fetcher = load(Request);
  const answers = await Promise.all([check(Fetcher, page(7)), check(Fetcher, page(9)), check(Fetcher, page(0))]);
  assert.deepEqual(answers, ['resolved', 'resolved', 'resolved']);
  assert.deepEqual(sent.map(r => r.url), Array(3).fill('https://rp.b.test/.well-known/webauthn'));
  assert.deepEqual(sent.map(r => r.attributes), [{ userContextId: 7 }, { userContextId: 9 }, { userContextId: 0 }]);
});

const PREF = 'stealthfox.requests.containers';

// The real BrowserContext and Browser.setExtraHTTPHeaders, on the default branch of a fake pref service.
function session() {
  const written = new Map();
  let next = 7;
  const modules = {
    Helper: class {},
    ContextualIdentityService: { create: () => ({ userContextId: next++ }), getPublicIdentities: () => [] },
    // BrowserHandler tells the tap of the network what a context declares (NetworkObserver.js).
    netTapContextChanged: () => {}, netTapContextGone: () => {},
  };
  const scope = () => ({
    ChromeUtils: { importESModule: () => modules },
    Services: {
      prefs: {
        getStringPref: (name, fallback) => written.has(name) ? written.get(name) : fallback,
        getDefaultBranch: () => ({ setStringPref: (name, value) => written.set(name, value) }),
      },
      obs: { addObserver() {}, removeObserver() {} },
      ppmm: { sharedData: { has: () => false, set() {}, delete() {}, flush() {} } },
    },
    Ci: {}, Cc: {}, Components: { results: {}, utils: {} }, dump: () => {},
  });
  const { TargetRegistry, BrowserContext } = loadJuggler('TargetRegistry.js', scope(), ['TargetRegistry', 'BrowserContext']);
  const { BrowserHandler } = loadJuggler('protocol/BrowserHandler.js', scope(), ['BrowserHandler']);
  const registry = Object.create(TargetRegistry.prototype);
  registry._browserContextIdToBrowserContext = new Map();
  registry._userContextIdToBrowserContext = new Map();
  const context = id => new BrowserContext(registry, id, false);
  const setHeaders = (browserContextId, headers) => BrowserHandler.prototype['Browser.setExtraHTTPHeaders']
      .call({ _targetRegistry: { browserContextForId: id => registry._browserContextIdToBrowserContext.get(id) } },
            { browserContextId, headers });
  return { written, context, setHeaders };
}

test("a request the browser makes for a page carries the page's origin attributes: what its context puts is written for the engine", () => {
  const { written, context, setHeaders } = session();
  const zero = context(undefined);
  const first = context('first');
  const second = context('second');
  assert.equal(written.get(PREF), undefined);

  second.setForceOffline(true);
  setHeaders('first', [{ name: 'X-A', value: 'one' }, { name: 'User-Agent', value: 'of a client' }]);
  first.setDefaultUserAgent('UA of the first');
  zero.setDefaultUserAgent('UA of the default');
  assert.equal(written.get(PREF), [
    '0 User-Agent: UA of the default',
    '7 User-Agent: UA of the first',
    '8 !offline',
  ].join('\n'));

  // A value cannot add a line.
  first.setDefaultUserAgent('two\n7 !offline');
  assert.equal(written.get(PREF), '0 User-Agent: UA of the default\n8 !offline');
  second.setForceOffline(false);
  assert.equal(written.get(PREF), '0 User-Agent: UA of the default');
});

test('the module is imported and packaged', () => {
  assert.ok(read(FETCHER).includes('from "moz-src:///' + HELPER + '";  // STEALTH-HOOK(network/load-context)\n'));
  assert.ok(read(DIR + 'moz.build').includes('MOZ_SRC_FILES += ["StealthRelatedOriginContext.sys.mjs"]  # STEALTH-HOOK(network/load-context)\n'));
});
