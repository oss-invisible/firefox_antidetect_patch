// The DoH state of the session follows the proxies the engine received.
//
// Names are resolved by the browser itself (TRR, one resolver over the session
// proxy), never by the host's resolver. The core declares the provider
// (network.trr.uri and network.trr.bootstrapAddr, user prefs); the engine
// publishes the excluded names and the list of the contexts that have a proxy
// (network.trr.stealth.contexts, read by the resolver hook per lookup) and, next
// to it, the list of those whose exit has no IPv6
// (network.trr.stealth.contexts-without-ipv6, read by StealthExitFamily.cpp) and, next to that, the list of
// those whose exit has no IPv4 (network.trr.stealth.contexts-without-ipv4, read by the engine for the DoH name)
// from the proxies it receives (TrrPrefs.js), at each event that changes the set: the
// browser proxy, a context proxy, a context that ends. No global
// network.trr.mode is written. A session whose proxy comes per context
// (Browser.setContextProxy, launch without proxy) is covered too.
//
// The real TargetRegistry, BrowserContext and TrrPrefs run here on stubs.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = rel => fs.readFileSync(path.join(ROOT, rel), 'utf8');

function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope);
  return scope.__names;
}

const Cr = { NS_BINDING_ABORTED: 0x804b0002, NS_ERROR_FAILURE: 0x80004005 };
const Ci = { nsIProtocolProxyChannelFilter: {} };

class EventEmitter {
  on() {}
  off() {}
  once() {}
  emit() {}
}

const { Helper } = load('Helper.js', {
  Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } },
  Services: { obs: { addObserver() {}, removeObserver() {} } },
  Ci, Cr,
  ChromeUtils: { importESModule: () => ({ EventEmitter }) },
}, ['Helper']);

// The user values of a pref branch, and the order of the writes.
function fakePrefs() {
  const user = new Map();
  const log = [];
  const need = name => {
    if (!user.has(name))
      throw new Error('NS_ERROR_UNEXPECTED ' + name);
    return user.get(name);
  };
  return {
    user, log,
    prefHasUserValue: name => user.has(name),
    getIntPref: need, getBoolPref: need,
    // Like Services.prefs: the fallback answers when nothing has a value.
    getStringPref: (name, fallback) => user.has(name) || fallback === undefined ? need(name) : fallback,
    setIntPref: (name, v) => { log.push(['set', name, v]); user.set(name, v); },
    setStringPref: (name, v) => { log.push(['set', name, v]); user.set(name, v); },
    setBoolPref: (name, v) => { log.push(['set', name, v]); user.set(name, v); },
    clearUserPref: name => { log.push(['clear', name]); user.delete(name); },
  };
}

const URI = 'https://mozilla.cloudflare-dns.com/dns-query';
const BOOTSTRAP = '162.159.61.4';

// The provider is the core's; the other three prefs are the engine's.
const DECLARED = ['network.trr.uri', 'network.trr.bootstrapAddr'];

const LIST = 'network.trr.stealth.contexts';
const NO_V6 = 'network.trr.stealth.contexts-without-ipv6';
const NO_V4 = 'network.trr.stealth.contexts-without-ipv4';

function trr(prefs) {
  return Object.fromEntries([...prefs.user]
      .filter(([k]) => k.startsWith('network.trr.') && !DECLARED.includes(k)));
}

function loadTrr(prefs) {
  // URL is a global of a Gecko module, and of node; a bare vm context has neither.
  return load('TrrPrefs.js', { Services: { prefs }, URL }, ['syncTrrPrefs']);
}

const proxy = (host, extra = {}) => ({ type: 'socks', host, port: 1080, bypass: [], ...extra });

// A registry and its contexts, as the constructor leaves them.
// `declared` emulates the core's declaration of the provider.
function session({ declared = true } = {}) {
  const prefs = fakePrefs();
  if (declared) {
    prefs.user.set('network.trr.uri', URI);
    prefs.user.set('network.trr.bootstrapAddr', BOOTSTRAP);
  }
  const { syncTrrPrefs } = loadTrr(prefs);
  let nextUserContextId = 10;
  const modules = {
    Helper, syncTrrPrefs,
    GoneContexts: load('GoneContexts.js', {}, ['GoneContexts']).GoneContexts,
    ContextualIdentityService: {
      create: () => ({ userContextId: nextUserContextId++ }),
      remove() {},
      getPublicIdentities: () => [],
    },
    newProxyInfoFor: p => {
      if (p.type === 'refused')
        throw new Error('NS_ERROR_NOT_IMPLEMENTED');
      return {};
    },
    proxyForHost: (record, host) => !record || record.bypass.some(s => host.endsWith(s)) ? null : record,
  };
  const { TargetRegistry, BrowserContext } = load('TargetRegistry.js', {
    Ci, Cc: {}, Components: { results: Cr },
    ChromeUtils: { importESModule: () => modules, getAllDOMProcesses: () => [] },
    Services: {
      prefs,
      obs: { notifyObservers() {} },
      ppmm: { sharedData: { has: () => false, set() {}, delete() {}, flush() {} } },
    },
    NetUtil: {},
    dump: () => {},
    setTimeout,
    Date,
  }, ['TargetRegistry', 'BrowserContext']);
  const registry = Object.create(TargetRegistry.prototype);
  registry._browserProxy = null;
  registry._browserProxyDecided = false;
  registry._browserProxyListeners = [];
  registry._proxiesWithClashingAuthCacheKeys = new Set();
  registry._browserContextIdToBrowserContext = new Map();
  registry._userContextIdToBrowserContext = new Map();
  const newContext = id => new BrowserContext(registry, id, false);
  return { registry, prefs, newContext };
}

test('launch proxy only: the five prefs are user values and the proxy name is excluded', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  assert.deepEqual(trr(prefs), {
    'network.trr.stealth.contexts': '*',
    'network.trr.stealth.contexts-without-ipv4': '',
    'network.trr.stealth.contexts-without-ipv6': '',
    'network.trr.exclude-etc-hosts': false,
    'network.trr.excluded-domains': 'gw.example',
  });
  assert.equal(prefs.user.has('network.trr.mode'), false, 'no global mode');
});

test('context proxy only (launch without proxy): the session resolves by DoH too', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  assert.deepEqual(trr(prefs), {}, 'no proxy yet: retail default, nothing written');
  const context = newContext('ctx-1');
  context.setProxy(proxy('ctx.example'));
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), String(context.userContextId));
  assert.equal(prefs.user.get(NO_V6), String(context.userContextId), 'a proxy that does not say v6 has no IPv6 exit');
  assert.equal(prefs.user.get('network.trr.exclude-etc-hosts'), false);
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'ctx.example');
  assert.equal(prefs.user.has('network.trr.mode'), false, 'no global mode');
});

test('both: browser proxy and context proxy, names of both excluded, sorted', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('zeta.example'));
  newContext('ctx-1').setProxy(proxy('alpha.example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'alpha.example,zeta.example');
  assert.match(prefs.user.get('network.trr.stealth.contexts'), /^\*,\d+$/);
});

test('names of two contexts are both excluded, and one name once', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  newContext('ctx-1').setProxy(proxy('b.example'));
  newContext('ctx-2').setProxy(proxy('a.example'));
  newContext('ctx-3').setProxy(proxy('b.example', { port: 1081 }));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'a.example,b.example');
});

test('a proxy given by IP (v4, v6, bracketed) is not excluded; one given by name is', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('203.0.113.7'));
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), '*', 'an IP proxy still turns DoH on');
  assert.equal(prefs.user.get('network.trr.excluded-domains'), '');
  newContext('ctx-1').setProxy(proxy('2001:db8::1'));
  newContext('ctx-2').setProxy(proxy('[2001:db8::2]'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), '');
  newContext('ctx-3').setProxy(proxy('Gw.Example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'gw.example');
});

// The DNS suffix match of network.trr.excluded-domains compares the ASCII name
// a lookup carries, so the list holds the ASCII (punycode, lowercase) form.
test('the excluded name is lowercase', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('GW.Example.COM'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'gw.example.com');
});

test('an internationalised proxy name is written in its punycode form', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('proxy.b\u00fccher.example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'proxy.xn--bcher-kva.example');
  newContext('ctx-1').setProxy(proxy('PROXY.B\u00dcCHER.example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'proxy.xn--bcher-kva.example',
      'the same name in another case and spelling is one entry');
});

test('a proxy name that is already punycode is kept as it is', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('proxy.xn--bcher-kva.example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'proxy.xn--bcher-kva.example');
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), '*');
});

test('an IPv6 literal with brackets is not a name, however it is spelled', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('[2001:DB8::1]'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), '');
  newContext('ctx-1').setProxy(proxy('[::1]'));
  newContext('ctx-2').setProxy(proxy('[::ffff:203.0.113.7]'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), '');
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), '*,' + [...registry._browserContextIdToBrowserContext.values()]
      .map(c => c.userContextId).join(','));
});

test('the trailing dot of a fully qualified proxy name is not written', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('Gw.Example.'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'gw.example');
  newContext('ctx-1').setProxy(proxy('gw.example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'gw.example', 'one entry for both spellings');
});

test('a name the URL parser refuses keeps its lowercased form', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('Bad Name.Example'));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'bad name.example');
});

// A profile restarted with the previous session's engine-owned prefs.
const STALE = () => ({
  'network.trr.stealth.contexts': '*',
  'network.trr.stealth.contexts-without-ipv4': '',
  'network.trr.stealth.contexts-without-ipv6': '',
  'network.trr.exclude-etc-hosts': false,
  'network.trr.excluded-domains': 'old.example',
});

test("a profile that still has the previous session's TRR prefs and a launch that sends setNoBrowserProxy first: the five are cleared, the provider is untouched", () => {
  const { registry, prefs } = session();
  for (const [name, value] of Object.entries(STALE()))
    prefs.user.set(name, value);
  prefs.log.length = 0;
  registry.setNoBrowserProxy();
  assert.deepEqual(trr(prefs), {});
  assert.deepEqual(prefs.log.map(e => e[0]), ['clear', 'clear', 'clear', 'clear', 'clear']);
  assert.deepEqual(prefs.log.filter(([, name]) => DECLARED.includes(name)), []);
  assert.equal(prefs.user.get('network.trr.uri'), URI);
  assert.equal(prefs.user.get('network.trr.bootstrapAddr'), BOOTSTRAP);
});

test("a profile with the previous session's TRR prefs and a first setBrowserProxy of a different proxy: excluded-domains is recomputed", () => {
  const { registry, prefs } = session();
  for (const [name, value] of Object.entries(STALE()))
    prefs.user.set(name, value);
  prefs.log.length = 0;
  registry.setBrowserProxy(proxy('new.example'));
  assert.deepEqual(trr(prefs), {
    'network.trr.stealth.contexts': '*',
    'network.trr.stealth.contexts-without-ipv4': '',
    'network.trr.stealth.contexts-without-ipv6': '',
    'network.trr.exclude-etc-hosts': false,
    'network.trr.excluded-domains': 'new.example',
  });
  assert.deepEqual(prefs.log, [['set', 'network.trr.excluded-domains', 'new.example']],
      'only the pref whose value differs is written');
  assert.equal(prefs.user.get('network.trr.uri'), URI);
  assert.equal(prefs.user.get('network.trr.bootstrapAddr'), BOOTSTRAP);
});

test('a context that ends stays in the set: what it left in flight still resolves through its proxy', async () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  const one = newContext('ctx-1');
  one.setProxy(proxy('one.example'));
  const two = newContext('ctx-2');
  two.setProxy(proxy('two.example'));
  const before = trr(prefs);
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'gw.example,one.example,two.example');
  await one.destroy();
  // A beacon sent as the context closed, an OCSP request, a retry: their lookups come after the destroy, and the resolver decides
  // from this list alone. Dropped from it, the context's names went to the host's resolver (hunt 43733181674, 10/10 on Linux and
  // Windows). Its proxy name stays excluded from DoH, since its requests still leave by that proxy (GoneContexts).
  assert.deepEqual(trr(prefs), before);
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), `*,${one.userContextId},${two.userContextId}`);
});

test('no proxy ever: the three prefs are absent; a context that had one keeps them for the life of the browser', async () => {
  const fresh = session();
  fresh.registry.setNoBrowserProxy();
  assert.deepEqual(trr(fresh.prefs), {}, 'retail without proxy is the default');
  fresh.registry.setBrowserProxy(proxy('gw.example'));
  assert.equal(fresh.prefs.user.get('network.trr.stealth.contexts'), '*');
  fresh.registry.setNoBrowserProxy();
  assert.deepEqual(trr(fresh.prefs), {}, 'the browser proxy removed, and no context ever had one: cleared');

  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const context = newContext('ctx-1');
  context.setProxy(proxy('ctx.example'));
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), String(context.userContextId));
  await context.destroy();
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), String(context.userContextId), 'the ended context is still proxied');
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'ctx.example');
});

test('setNoBrowserProxy with a context proxy still present leaves DoH on', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  newContext('ctx-1').setProxy(proxy('ctx.example'));
  const context = [...registry._browserContextIdToBrowserContext.values()].find(c => c._proxy);
  registry.setNoBrowserProxy();
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), String(context.userContextId));
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'ctx.example');
});

test('setNoBrowserProxy with no context proxy: mode stays the default', () => {
  const { registry, prefs, newContext } = session();
  newContext('ctx-1');
  registry.setNoBrowserProxy();
  assert.deepEqual(trr(prefs), {});
  assert.equal(prefs.user.has('network.trr.stealth.contexts'), false);
});

test('Browser.setBrowserProxy writes the prefs before it lifts the hold', () => {
  const { registry, prefs } = session();
  const seen = [];
  registry.onBrowserProxyDecided(() => seen.push(trr(prefs)));
  registry.setBrowserProxy(proxy('gw.example'));
  assert.equal(seen.length, 1);
  assert.equal(seen[0]['network.trr.stealth.contexts'], '*');
  assert.equal(seen[0]['network.trr.excluded-domains'], 'gw.example');
  // The same for the explicit no-proxy decision: cleared before the hold lifts.
  seen.length = 0;
  registry.setNoBrowserProxy();
  assert.deepEqual(seen, [{}]);
});

test('a proxy the engine refuses touches no pref and does not lift the hold', () => {
  const { registry, prefs, newContext } = session();
  let lifted = 0;
  registry.onBrowserProxyDecided(() => lifted++);
  assert.throws(() => registry.setBrowserProxy(proxy('gw.example', { type: 'refused' })), /NOT_IMPLEMENTED/);
  assert.throws(() => newContext('ctx-1').setProxy(proxy('c.example', { type: 'refused' })), /NOT_IMPLEMENTED/);
  assert.deepEqual(trr(prefs), {});
  assert.equal(lifted, 0);
});

test('a pref that cannot be written refuses the command and leaves the proxy unset', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  prefs.setBoolPref = () => { throw new Error('NS_ERROR_FAILURE'); };
  const context = newContext('ctx-1');
  assert.throws(() => context.setProxy(proxy('c.example')), /NS_ERROR_FAILURE/);
  assert.equal(context._proxy, null, 'a proxy with no DoH behind it would leak the names');
  assert.throws(() => registry.setBrowserProxy(proxy('gw.example')), /NS_ERROR_FAILURE/);
  assert.equal(registry._browserProxy, null);
});

test('the sync is idempotent: it writes only the prefs whose value changes', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  const written = prefs.log.length;
  registry.setBrowserProxy(proxy('gw.example', { port: 9999 }));
  assert.equal(prefs.log.length, written, 'same state, no write');
  const one = newContext('ctx-1');
  one.setProxy(proxy('gw.example'));
  assert.deepEqual(prefs.log.slice(written), [
    ['set', NO_V6, String(one.userContextId)],
    ['set', 'network.trr.stealth.contexts', '*,' + one.userContextId],
  ], 'the same name, a new context: only the two lists change, the one without IPv6 first');
  const again = prefs.log.length;
  one.setProxy(proxy('gw.example', { port: 9999 }));
  assert.equal(prefs.log.length, again, 'same state, no write');
  const two = newContext('ctx-2');
  two.setProxy(proxy('other.example'));
  assert.deepEqual(prefs.log.slice(again), [
    ['set', 'network.trr.excluded-domains', 'gw.example,other.example'],
    ['set', NO_V6, `${one.userContextId},${two.userContextId}`],
    ['set', 'network.trr.stealth.contexts', `*,${one.userContextId},${two.userContextId}`],
  ], 'the names first, then the list without IPv6, the list last');
});

test('the list is the last pref written when DoH turns on and the first cleared when it turns off', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  assert.equal(prefs.log.at(-1)[1], 'network.trr.stealth.contexts');
  assert.equal(prefs.log.at(-2)[1], NO_V6, 'the one without IPv6 just before the list');
  assert.equal(prefs.log.at(-3)[1], NO_V4, 'the one without IPv4 before that');
  assert.equal(prefs.log.length, 5);
  prefs.log.length = 0;
  registry.setNoBrowserProxy();
  assert.equal(prefs.log[0][1], 'network.trr.stealth.contexts');
  assert.equal(prefs.log[1][1], NO_V6, 'the one without IPv6 right after the list');
  assert.equal(prefs.log[2][1], NO_V4, 'the one without IPv4 after that');
  assert.deepEqual(prefs.log.map(e => e[0]), ['clear', 'clear', 'clear', 'clear', 'clear']);
});

// network.trr.mode is nobody's but the user's: the DoH service stays in mode 0
// and the resolver hook chooses per lookup.
test('the engine never writes network.trr.mode, whatever the events', async () => {
  const { registry, prefs, newContext } = session();
  const context = newContext('ctx-1');
  registry.setBrowserProxy(proxy('gw.example'));
  context.setProxy(proxy('ctx.example'));
  registry.setNoBrowserProxy();
  await context.destroy();
  assert.deepEqual(prefs.log.filter(([, name]) => name === 'network.trr.mode'), []);
  assert.equal(prefs.user.has('network.trr.mode'), false);
});

test('a mode set by something else is not touched', () => {
  for (const mode of [0, 2, 5]) {
    const { registry, prefs } = session();
    prefs.user.set('network.trr.mode', mode);
    registry.setBrowserProxy(proxy('gw.example'));
    registry.setNoBrowserProxy();
    assert.equal(prefs.user.get('network.trr.mode'), mode);
    assert.deepEqual(prefs.log.filter(([, name]) => name === 'network.trr.mode'), []);
  }
});

// Earlier versions wrote mode 3 while a proxy existed; a profile that keeps it
// would send every lookup over DoH and the per-lookup choice would never run.
test('a mode 3 left by an earlier version is cleared at the first sync, with or without a proxy', () => {
  for (const event of [r => r.setNoBrowserProxy(), r => r.setBrowserProxy(proxy('gw.example'))]) {
    const { registry, prefs } = session();
    prefs.user.set('network.trr.mode', 3);
    event(registry);
    assert.equal(prefs.user.has('network.trr.mode'), false);
    assert.deepEqual(prefs.log[0], ['clear', 'network.trr.mode']);
  }
});

test('a mode 3 is left alone when the provider is not declared by the core', () => {
  const { registry, prefs } = session({ declared: false });
  prefs.user.set('network.trr.mode', 3);
  registry.setNoBrowserProxy();
  assert.equal(prefs.user.get('network.trr.mode'), 3);
});

test('the engine never writes or clears the provider the core declared', () => {
  const { registry, prefs, newContext } = session();
  const touched = () => prefs.log.filter(([, name]) => DECLARED.includes(name));
  registry.setBrowserProxy(proxy('gw.example'));
  newContext('ctx-1').setProxy(proxy('ctx.example'));
  registry.setNoBrowserProxy();
  registry.setBrowserProxy(proxy('gw.example', { port: 9999 }));
  assert.deepEqual(touched(), []);
  registry.setNoBrowserProxy();
  assert.match(prefs.user.get('network.trr.stealth.contexts'), /^\d+$/, 'a context proxy is still present');
  assert.equal(prefs.user.get('network.trr.uri'), URI);
  assert.equal(prefs.user.get('network.trr.bootstrapAddr'), BOOTSTRAP);
});

test('with every proxy gone the five are cleared and the provider stays', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  registry.setNoBrowserProxy();
  assert.deepEqual(trr(prefs), {});
  assert.deepEqual(prefs.log.filter(([, name]) => DECLARED.includes(name)), []);
  assert.equal(prefs.user.get('network.trr.uri'), URI);
  assert.equal(prefs.user.get('network.trr.bootstrapAddr'), BOOTSTRAP);
});

test('a provider the core declared with other values is left as it is', () => {
  const { registry, prefs } = session();
  prefs.user.set('network.trr.uri', 'https://other.example/dns-query');
  prefs.user.set('network.trr.bootstrapAddr', '192.0.2.1');
  registry.setBrowserProxy(proxy('gw.example'));
  assert.equal(prefs.user.get('network.trr.uri'), 'https://other.example/dns-query');
  assert.equal(prefs.user.get('network.trr.bootstrapAddr'), '192.0.2.1');
  assert.equal(prefs.user.get('network.trr.stealth.contexts'), '*');
});

test('DoH with no declared uri refuses the command, writes nothing, restores the proxy', () => {
  const { registry, prefs, newContext } = session({ declared: false });
  assert.throws(() => registry.setBrowserProxy(proxy('gw.example')), /network\.trr\.uri/);
  assert.equal(registry._browserProxy, null);
  const context = newContext('ctx-1');
  assert.throws(() => context.setProxy(proxy('c.example')), /network\.trr\.uri/);
  assert.equal(context._proxy, null, 'a proxy with no DoH behind it would leak the names');
  assert.deepEqual(prefs.log, [], 'nothing is written before the refusal');
  assert.equal(prefs.user.has('network.trr.stealth.contexts'), false);
});

test('an empty uri counts as no declaration, and no proxy needs none', () => {
  const { registry, prefs } = session({ declared: false });
  prefs.user.set('network.trr.uri', '');
  assert.throws(() => registry.setBrowserProxy(proxy('gw.example')), /network\.trr\.uri/);
  registry.setNoBrowserProxy();
  assert.deepEqual(trr(prefs), {});
});

test('TrrPrefs.js holds no provider: no constant, no address, no name', () => {
  const text = read('TrrPrefs.js');
  assert.doesNotMatch(text, /TRR_URI|TRR_BOOTSTRAP|162\.159|cloudflare/i);
  assert.doesNotMatch(text, /['"]network\.trr\.bootstrapAddr['"]/);
  // The only mention of the uri is the read of the core's declaration.
  assert.equal(text.match(/['"]network\.trr\.uri['"]/g).length, 1);
  assert.match(text, /getStringPref\('network\.trr\.uri', ''\)/);
  for (const file of ['TargetRegistry.js', 'SessionRoute.js', 'EarlyProxyHold.js', 'NetworkObserver.js',
    'protocol/BrowserHandler.js'])
    assert.doesNotMatch(read(file), /162\.159\.61\.4|cloudflare-dns/, file);
});

// What the core measures about the exit of a context's own proxy (`v6`, Browser.setContextProxy) reaches the engine in the list
// network.trr.stealth.contexts-without-ipv6: the contexts with a proxy of their own whose exit does not have IPv6.
test('a context whose exit has IPv6 is not in the list without IPv6; one that has none, or does not say, is', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const yes = newContext('yes');
  yes.setProxy(proxy('yes.example', { v6: true }));
  assert.equal(yes._proxy.v6, true, 'the record keeps what the core said');
  assert.equal(prefs.user.get(NO_V6), '', 'the only context has IPv6: the list is there and empty');
  assert.equal(prefs.user.get(LIST), String(yes.userContextId), 'v6 does not change who is proxied');
  const no = newContext('no');
  no.setProxy(proxy('no.example', { v6: false }));
  assert.equal(prefs.user.get(NO_V6), String(no.userContextId));
  const silent = newContext('silent');
  silent.setProxy(proxy('silent.example'));
  assert.equal(silent._proxy.v6, undefined);
  assert.equal(prefs.user.get(NO_V6), `${no.userContextId},${silent.userContextId}`, 'v6 absent is: no IPv6');
  const yes2 = newContext('yes2');
  yes2.setProxy(proxy('yes2.example', { v6: true }));
  assert.equal(prefs.user.get(NO_V6), `${no.userContextId},${silent.userContextId}`, 'a second context with IPv6 is not listed');
  assert.equal(prefs.user.get(LIST), [yes, no, silent, yes2].map(c => c.userContextId).join(','), 'all four are proxied');
});

test('the list without IPv6 holds two contexts, ascending, and a context once', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const a = newContext('a');
  const b = newContext('b');
  b.setProxy(proxy('b.example', { v6: false }));
  a.setProxy(proxy('a.example', { v6: false }));
  assert.equal(prefs.user.get(NO_V6), `${a.userContextId},${b.userContextId}`);
  a.setProxy(proxy('a.example', { v6: false, port: 1081 }));
  assert.equal(prefs.user.get(NO_V6), `${a.userContextId},${b.userContextId}`, 'replaced: still once');
});

test('a context whose measure changes rewrites the list without IPv6, and only that list', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const context = newContext('ctx');
  context.setProxy(proxy('c.example', { v6: true }));
  assert.equal(prefs.user.get(NO_V6), '');
  prefs.log.length = 0;
  context.setProxy(proxy('c.example', { v6: false }));
  assert.equal(context._proxy.v6, false);
  assert.deepEqual(prefs.log, [['set', NO_V6, String(context.userContextId)]], 'true to false: listed, nothing else written');
  prefs.log.length = 0;
  context.setProxy(proxy('c.example', { v6: true }));
  assert.deepEqual(prefs.log, [['set', NO_V6, '']], 'false to true: gone from the list, nothing else written');
  prefs.log.length = 0;
  context.setProxy(proxy('c.example', { v6: true, port: 1081 }));
  assert.deepEqual(prefs.log, [], 'the same measure: silent');
  context.setProxy(proxy('c.example'));
  assert.equal(prefs.user.get(NO_V6), String(context.userContextId), 'a measure that is no longer said is: no IPv6');
});

test('the browser-wide proxy is never in the list without IPv6, and a context without a proxy of its own is not', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('gw.example', { v6: false }));
  newContext('plain');
  assert.equal(prefs.user.get(NO_V6), '', 'the exit of the launch is the declared network, read in C++');
  assert.equal(prefs.user.get(LIST), '*');
  const own = newContext('own');
  own.setProxy(proxy('own.example'));
  assert.equal(prefs.user.get(NO_V6), String(own.userContextId));
  assert.equal(prefs.user.get(LIST), `*,${own.userContextId}`);
});

test('a context that ended stays in the list without IPv6, or out of it, as its record said', async () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const yes = newContext('yes');
  yes.setProxy(proxy('yes.example', { v6: true }));
  const no = newContext('no');
  no.setProxy(proxy('no.example', { v6: false }));
  const plain = newContext('plain');
  await no.destroy();
  await yes.destroy();
  await plain.destroy();
  assert.equal(prefs.user.get(LIST), `${yes.userContextId},${no.userContextId}`, 'both ended contexts are still proxied');
  assert.equal(prefs.user.get(NO_V6), String(no.userContextId),
      'its lookups in flight still know the family of its exit; the one with IPv6 is still not listed');
  const later = newContext('later');
  later.setProxy(proxy('later.example', { v6: true }));
  assert.equal(prefs.user.get(NO_V6), String(no.userContextId), 'a new context does not inherit an ended one');
});

test('the list without IPv6 goes before the list of the proxied contexts when it turns on, after it when it turns off', () => {
  const { registry, prefs, newContext } = session();
  // What the one without IPv6 says at the instant the list of the proxied contexts is written.
  const seen = [];
  const set = prefs.setStringPref;
  prefs.setStringPref = (name, value) => {
    if (name === LIST)
      seen.push([value, prefs.user.get(NO_V6)]);
    set(name, value);
  };
  registry.setNoBrowserProxy();
  const one = newContext('one');
  one.setProxy(proxy('one.example'));
  assert.deepEqual(seen, [[String(one.userContextId), String(one.userContextId)]],
      'the family of the context is known before the list says it is proxied');
  seen.length = 0;
  const two = newContext('two');
  two.setProxy(proxy('two.example', { v6: false }));
  assert.deepEqual(seen, [[`${one.userContextId},${two.userContextId}`, `${one.userContextId},${two.userContextId}`]]);
  assert.deepEqual(prefs.log.slice(-2).map(e => e[1]), [NO_V6, LIST]);
  // Turning off: the list of the proxied contexts is cleared first, the one without IPv6 after it.
  const { registry: other, prefs: otherPrefs } = session();
  other.setBrowserProxy(proxy('gw.example'));
  otherPrefs.log.length = 0;
  other.setNoBrowserProxy();
  assert.deepEqual(otherPrefs.log.map(e => e[1]), [LIST, NO_V6, NO_V4, 'network.trr.exclude-etc-hosts', 'network.trr.excluded-domains']);
});

test('a write that throws puts the list without IPv6 back too', () => {
  for (const target of [LIST, NO_V6]) {
    const { registry, prefs, newContext } = session();
    registry.setNoBrowserProxy();
    const a = newContext('a');
    a.setProxy(proxy('a.example', { v6: true }));
    const before = new Map(prefs.user);
    const b = newContext('b');
    const set = prefs.setStringPref;
    prefs.setStringPref = (name, value) => {
      if (name === target)
        throw new Error('NS_ERROR_FAILURE ' + name);
      set(name, value);
    };
    assert.throws(() => b.setProxy(proxy('b.example', { v6: false })), /NS_ERROR_FAILURE/, target);
    assert.equal(b._proxy, null);
    assert.equal(prefs.user.get(NO_V6), '', `${target}: the list without IPv6 is what the restored registry says`);
    assert.equal(prefs.user.get(LIST), String(a.userContextId), target);
    assert.deepEqual([...prefs.user].sort(), [...before].sort(), target);
    // The very first proxy: nothing is left behind.
    const fresh = session();
    fresh.registry.setNoBrowserProxy();
    const setFresh = fresh.prefs.setStringPref;
    fresh.prefs.setStringPref = (name, value) => {
      if (name === target)
        throw new Error('NS_ERROR_FAILURE ' + name);
      setFresh(name, value);
    };
    assert.throws(() => fresh.newContext('c').setProxy(proxy('c.example')), /NS_ERROR_FAILURE/, target);
    assert.deepEqual(trr(fresh.prefs), {}, `${target}: no list is left behind`);
  }
});

test('the list without IPv6 is cleared with the others when the last proxy leaves, and written empty for a launch proxy', () => {
  const { registry, prefs } = session();
  registry.setBrowserProxy(proxy('gw.example'));
  assert.equal(prefs.user.has(NO_V6), true);
  assert.equal(prefs.user.get(NO_V6), '');
  registry.setNoBrowserProxy();
  assert.equal(prefs.user.has(NO_V6), false);
  const fresh = session();
  fresh.registry.setNoBrowserProxy();
  assert.equal(fresh.prefs.user.has(NO_V6), false, 'no proxy ever: absent');
});

// The field travels from the protocol to the record of the context, and only for a context.
test('v6 is a field of Browser.setContextProxy, passed on to the record of the context, and of nothing else', () => {
  const protocol = read('protocol/Protocol.js');
  const between = (text, from, to) => text.slice(text.indexOf(from), text.indexOf(to, text.indexOf(from)));
  assert.match(between(protocol, "'setContextProxy': {", "'setHTTPCredentials': {"), /\bv6: t\.Optional\(t\.Boolean\)/);
  assert.doesNotMatch(between(protocol, "'setBrowserProxy': {", "'setContextProxy': {"), /\bv6\b/);
  assert.equal((protocol.match(/\bv6: t\.Optional\(t\.Boolean\)/g) || []).length, 1);
  const handler = read('protocol/BrowserHandler.js');
  assert.match(handler, /\['Browser\.setContextProxy'\]\(\{[^}]*\bv6\b[^}]*\}\)[\s\S]*?setProxy\(\{[^}]*\bv6\b[^}]*\}\)/);
  assert.doesNotMatch(between(handler, "['Browser.setBrowserProxy']", "['Browser.setNoBrowserProxy']"), /\bv6\b/);
  assert.equal(read('TrrPrefs.js').match(/'network\.trr\.stealth\.contexts-without-ipv6'/g).length, 1, 'the name is written once');
});

test('the registry calls the one function at each event, before the hold lifts', () => {
  const text = read('TargetRegistry.js');
  assert.match(text, /importESModule\('resource:\/\/gre\/modules\/juggler\/TrrPrefs\.js'\)/);
  const between = (from, to) => text.slice(text.indexOf(from), text.indexOf(to, text.indexOf(from)));
  const browserProxy = between('  setBrowserProxy(proxy) {', '  get browserProxyDecided()');
  assert.ok(browserProxy.indexOf('this._syncTrrPrefs()') > 0);
  assert.ok(browserProxy.indexOf('this._syncTrrPrefs()') < browserProxy.indexOf('this._decideBrowserProxy()'));
  const noProxy = between('  setNoBrowserProxy() {', '  get browserProxyDecided()');
  assert.ok(noProxy.indexOf('this._syncTrrPrefs()') > 0);
  assert.ok(noProxy.indexOf('this._syncTrrPrefs()') < noProxy.indexOf('this._decideBrowserProxy()'));
  const contextProxy = between('  setProxy(proxy) {', '  setIgnoreHTTPSErrors(');
  assert.match(contextProxy, /this\._registry\._syncTrrPrefs\(\)/);
  const destroy = between('  async destroy() {', '  async setServiceWorkersBlocked(');
  assert.ok(destroy.indexOf('_userContextIdToBrowserContext.delete') < destroy.indexOf('this._registry._syncTrrPrefs()'));
  // One function recomputes the state; nothing else in the Juggler writes a TRR pref.
  for (const file of ['SessionRoute.js', 'EarlyProxyHold.js', 'NetworkObserver.js', 'protocol/BrowserHandler.js'])
    assert.doesNotMatch(read(file), /network\.trr\./, file);
});

test('TrrPrefs.js is installed with the other modules', () => {
  assert.match(read('moz.build'), /"StealthCursor\.js",\n\s+"StealthFirstPage\.sys\.mjs",\n\s+"StrokeBirth\.js",\n\s+"TargetRegistry\.js",\n\s+"Trace\.js",\n\s+"TrrPrefs\.js",\n\]/);
});

// localhost and local resolve natively on purpose, as a retail Firefox does, in
// addition to the proxy names in network.trr.excluded-domains: the engine keeps
// Mozilla's built-in exclusions and neither writes nor clears them.
test("the built-in exclusions of retail stay: 'localhost,local', untouched by TrrPrefs.js", () => {
  const text = read('TrrPrefs.js');
  assert.doesNotMatch(text, /builtin-excluded-domains/);
  const tree = path.join(ROOT, '..');
  const lines = execFileSync('git', ['grep', '-n', 'network.trr.builtin-excluded-domains', '--', 'modules/libpref/init/all.js'],
      { cwd: tree, encoding: 'utf8' }).trim().split(/\r?\n/);
  assert.equal(lines.length, 1, 'declared once');
  assert.match(lines[0], /pref\("network\.trr\.builtin-excluded-domains", "localhost,local"\);/);
});

// What the core measures about the IPv4 of the exit of a context's own proxy (`v4`, Browser.setContextProxy) reaches the engine in
// network.trr.stealth.contexts-without-ipv4. Unlike `v6`, an ABSENT `v4` is an exit WITH IPv4: a client that does not know the field
// changes nothing.
test('a context whose exit says v4 false is in the list without IPv4; one that has IPv4, or does not say, is not', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const silent = newContext('silent');
  silent.setProxy(proxy('silent.example'));
  assert.equal(silent._proxy.v4, undefined);
  assert.equal(prefs.user.get(NO_V4), '', 'v4 absent is: IPv4 (the list is there and empty)');
  const yes = newContext('yes');
  yes.setProxy(proxy('yes.example', { v4: true }));
  assert.equal(yes._proxy.v4, true, 'the record keeps what the core said');
  assert.equal(prefs.user.get(NO_V4), '');
  const no = newContext('no');
  no.setProxy(proxy('no.example', { v4: false }));
  assert.equal(no._proxy.v4, false);
  assert.equal(prefs.user.get(NO_V4), String(no.userContextId));
  assert.equal(prefs.user.get(LIST), [silent, yes, no].map(c => c.userContextId).join(','), 'v4 does not change who is proxied');
  assert.equal(prefs.user.get(NO_V6), [silent, yes, no].map(c => c.userContextId).join(','), 'and says nothing about IPv6');
  const no2 = newContext('no2');
  no2.setProxy(proxy('no2.example', { v4: false, v6: true }));
  assert.equal(prefs.user.get(NO_V4), `${no.userContextId},${no2.userContextId}`, 'ascending, once each');
  assert.equal(prefs.user.get(NO_V6), [silent, yes, no].map(c => c.userContextId).join(','), 'v6 true is out of the list without IPv6');
});

test('a context whose measure of IPv4 changes rewrites the list without IPv4, and only that list', () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const context = newContext('ctx');
  context.setProxy(proxy('c.example'));
  assert.equal(prefs.user.get(NO_V4), '');
  prefs.log.length = 0;
  context.setProxy(proxy('c.example', { v4: false }));
  assert.deepEqual(prefs.log, [['set', NO_V4, String(context.userContextId)]], 'v4 false: listed, nothing else written');
  prefs.log.length = 0;
  context.setProxy(proxy('c.example', { v4: true }));
  assert.deepEqual(prefs.log, [['set', NO_V4, '']], 'v4 true: gone from the list, nothing else written');
  prefs.log.length = 0;
  context.setProxy(proxy('c.example'));
  assert.deepEqual(prefs.log, [], 'a measure that is no longer said is IPv4: silent');
});

test('the browser-wide proxy is never in the list without IPv4, and a context without a proxy of its own is not', () => {
  const { registry, prefs, newContext } = session();
  registry.setBrowserProxy(proxy('gw.example', { v4: false }));
  newContext('plain');
  assert.equal(prefs.user.get(NO_V4), '', 'the exit of the launch is the declared network, read in C++');
  const own = newContext('own');
  own.setProxy(proxy('own.example', { v4: false }));
  assert.equal(prefs.user.get(NO_V4), String(own.userContextId));
});

test('a context that ended stays in the list without IPv4, or out of it, as its record said', async () => {
  const { registry, prefs, newContext } = session();
  registry.setNoBrowserProxy();
  const yes = newContext('yes');
  yes.setProxy(proxy('yes.example', { v4: true }));
  const silent = newContext('silent');
  silent.setProxy(proxy('silent.example'));
  const no = newContext('no');
  no.setProxy(proxy('no.example', { v4: false }));
  await no.destroy();
  await yes.destroy();
  await silent.destroy();
  assert.equal(prefs.user.get(NO_V4), String(no.userContextId), 'its lookups in flight still know the family of its exit');
  const later = newContext('later');
  later.setProxy(proxy('later.example', { v4: true }));
  assert.equal(prefs.user.get(NO_V4), String(no.userContextId), 'a new context does not inherit an ended one');
});

test('the list without IPv4 is written before the list of the proxied contexts, and cleared with the others when the last proxy leaves', () => {
  const { registry, prefs, newContext } = session();
  const seen = [];
  const set = prefs.setStringPref;
  prefs.setStringPref = (name, value) => {
    if (name === LIST)
      seen.push([value, prefs.user.get(NO_V4)]);
    set(name, value);
  };
  registry.setNoBrowserProxy();
  const one = newContext('one');
  one.setProxy(proxy('one.example', { v4: false }));
  assert.deepEqual(seen, [[String(one.userContextId), String(one.userContextId)]],
      'the family of the context is known before the list says it is proxied');
  const { registry: other, prefs: otherPrefs } = session();
  other.setBrowserProxy(proxy('gw.example'));
  assert.equal(otherPrefs.user.get(NO_V4), '', 'written empty for a launch proxy');
  other.setNoBrowserProxy();
  assert.equal(otherPrefs.user.has(NO_V4), false, 'cleared with the others');
  const fresh = session();
  fresh.registry.setNoBrowserProxy();
  assert.equal(fresh.prefs.user.has(NO_V4), false, 'no proxy ever: absent');
});

test('a write that throws puts the list without IPv4 back too', () => {
  for (const target of [LIST, NO_V4]) {
    const { registry, prefs, newContext } = session();
    registry.setNoBrowserProxy();
    const a = newContext('a');
    a.setProxy(proxy('a.example', { v4: true }));
    const before = new Map(prefs.user);
    const b = newContext('b');
    const set = prefs.setStringPref;
    prefs.setStringPref = (name, value) => {
      if (name === target)
        throw new Error('NS_ERROR_FAILURE ' + name);
      set(name, value);
    };
    assert.throws(() => b.setProxy(proxy('b.example', { v4: false })), /NS_ERROR_FAILURE/, target);
    assert.equal(b._proxy, null);
    assert.equal(prefs.user.get(NO_V4), '', `${target}: the list without IPv4 is what the restored registry says`);
    assert.deepEqual([...prefs.user].sort(), [...before].sort(), target);
  }
});

// The field travels from the protocol to the record of the context, and only for a context.
test('v4 is a field of Browser.setContextProxy, passed on to the record of the context, and of nothing else', () => {
  const protocol = read('protocol/Protocol.js');
  const between = (text, from, to) => text.slice(text.indexOf(from), text.indexOf(to, text.indexOf(from)));
  assert.match(between(protocol, "'setContextProxy': {", "'setHTTPCredentials': {"), /\bv4: t\.Optional\(t\.Boolean\)/);
  assert.doesNotMatch(between(protocol, "'setBrowserProxy': {", "'setContextProxy': {"), /\bv4\b/);
  assert.equal((protocol.match(/\bv4: t\.Optional\(t\.Boolean\)/g) || []).length, 1);
  const handler = read('protocol/BrowserHandler.js');
  assert.match(handler, /\['Browser\.setContextProxy'\]\(\{[^}]*\bv4\b[^}]*\}\)[\s\S]*?setProxy\(\{[^}]*\bv4\b[^}]*\}\)/);
  assert.doesNotMatch(between(handler, "['Browser.setBrowserProxy']", "['Browser.setNoBrowserProxy']"), /\bv4\b/);
  assert.equal(read('TrrPrefs.js').match(/'network\.trr\.stealth\.contexts-without-ipv4'/g).length, 1, 'the name is written once');
});
