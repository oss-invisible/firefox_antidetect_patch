// The road of a request (its proxy, its cookie jar, its cache) is the one of the context written on its channel, and a request
// made for a page leaves by the road of the page's context. The filter that gives every channel its road checks it: where the
// principals or the browsing context of the load info name a context the channel does not, the request stays off the
// network. An HTTP channel may still be
// answered by the cache or by a service worker (LOAD_ONLY_FROM_CACHE), any other channel is cancelled, and one line with a
// fixed text and no address says it.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = rel => fs.readFileSync(path.join(ROOT, rel), 'utf8');

function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope);
  return scope.__names;
}

const Cr = { NS_ERROR_NET_RESET: 0x804b0014, NS_ERROR_FAILURE: 0x80004005 };
// The two kinds of channel the filter is asked about: an HTTP channel reads its cache (nsICachingChannel), the others
// (a preconnect, a TCPSocket) do not.
class CachingChannel {}
CachingChannel.LOAD_ONLY_FROM_CACHE = 1 << 30;
const Ci = {
  nsIProtocolProxyChannelFilter: {},
  nsIHttpChannelInternal: class {},
  nsICachingChannel: CachingChannel,
  nsITransportSecurityInfo: {},
};

const LINE = 'Juggler: held back a request born outside the context of its page\n';
const DEFAULT = { default: true };

const said = [];

// NetworkObserver on a registry whose session road is decided, so the filter answers each channel at once.
function observe() {
  let registered = null;
  const registry = {
    browserProxyDecided: true,
    onBrowserProxyDecided() {},
    getProxyInfo: () => null,
  };
  const { NetworkObserver: Observer } = load('NetworkObserver.js', {
    Components: { classes: { '@mozilla.org/network/protocol-proxy-service;1': { getService: () => ({
      registerChannelFilter: f => { registered = f; },
    }) },
                              // The tap of the network, which NetworkObserver starts when it is built.
                              '@mozilla.org/juggler/nettap;1': { getService: () => ({ start() {} }) } }, interfaces: Ci, utils: {}, results: Cr, manager: {},
                  Constructor: () => function () {} },
    ChromeUtils: {
      importESModule: () => ({
        Helper: class { decorateAsEventEmitter() {} addObserver() { return () => {}; } },
        ChannelEventSinkFactory: { getService: () => ({ registerCollector() {} }) },
        NetUtil: {},
        say: text => said.push(text),
        sayWhenHeldTooLong: () => {},
        proxyInfoForChannel: () => null,
        answerProxyChallenge: () => false,
      }),
      generateQI: () => () => {},
    },
    Services: { obs: { addObserver() {}, notifyObservers() {} }, prefs: { getStringPref: (name, fallback) => fallback } },
    dump: () => {},
  }, ['NetworkObserver']);
  new Observer(registry);
  assert.ok(registered, 'the filter is registered when the observer starts');
  return registered;
}

const of = userContextId => ({ originAttributes: { userContextId } });

// A channel on context `own`; `named` is what its load info says of the load: triggeringPrincipal, loadingPrincipal,
// browsingContext (nothing = a principal that is not there, the system principal and the like are context 0).
function channel({ own = 0, named = {}, caching = true }) {
  const made = caching ? new CachingChannel() : {};
  Object.assign(made, {
    URI: { host: 'some.example' },
    loadFlags: 0,
    cancelled: [],
    cancel(status) { this.cancelled.push(status); },
    loadInfo: { ...of(own), ...named },
  });
  return made;
}

function ask(filter, made) {
  const answers = [];
  said.length = 0;
  filter.applyFilter(made, DEFAULT, { onProxyFilterResult: info => answers.push(info) });
  assert.deepEqual(answers, [DEFAULT], 'the filter is answered once, with the road of the channel');
  return made;
}

test('each thing a load info says of its context keeps a request of another context off the network', () => {
  const filter = observe();
  for (const holder of ['triggeringPrincipal', 'loadingPrincipal', 'browsingContext']) {
    const made = ask(filter, channel({ named: { [holder]: of(7) } }));
    assert.equal(made.loadFlags, CachingChannel.LOAD_ONLY_FROM_CACHE, holder);
    assert.deepEqual(made.cancelled, [], holder);
    assert.deepEqual(said, [LINE], holder);
  }
});

test('a request of a context that names another one is held as well', () => {
  const made = ask(observe(), channel({ own: 7, named: { triggeringPrincipal: of(8) } }));
  assert.equal(made.loadFlags, CachingChannel.LOAD_ONLY_FROM_CACHE);
  assert.deepEqual(said, [LINE]);
});

test('a channel with no cache is cancelled instead', () => {
  const made = ask(observe(), channel({ named: { triggeringPrincipal: of(7) }, caching: false }));
  assert.deepEqual(made.cancelled, [Cr.NS_ERROR_NET_RESET]);
  assert.deepEqual(said, [LINE]);
});

test('a request born in its context leaves as before', () => {
  const filter = observe();
  const born = [
    ['the context everywhere', { own: 7, named: { triggeringPrincipal: of(7), loadingPrincipal: of(7), browsingContext: of(7) } }],
    ['a system principal that navigates a page of the context', { own: 7, named: { triggeringPrincipal: of(0), browsingContext: of(7) } }],
    ['a document load, which has no loading principal', { own: 7, named: { triggeringPrincipal: of(7), loadingPrincipal: null, browsingContext: of(7) } }],
    ['the default context', { own: 0, named: { triggeringPrincipal: of(0), loadingPrincipal: of(0), browsingContext: of(0) } }],
    ['a load of the browser itself', { own: 0, named: { triggeringPrincipal: of(0) } }],
    ['a load info that names nothing else', { own: 7 }],
  ];
  for (const [what, shape] of born) {
    for (const caching of [true, false]) {
      const made = ask(filter, channel({ ...shape, caching }));
      assert.equal(made.loadFlags, 0, what);
      assert.deepEqual(made.cancelled, [], what);
      assert.deepEqual(said, [], what);
    }
  }
});

test('a channel with no load info is left alone', () => {
  const made = channel({});
  delete made.loadInfo;
  ask(observe(), made);
  assert.equal(made.loadFlags, 0);
  assert.deepEqual(said, []);
});
