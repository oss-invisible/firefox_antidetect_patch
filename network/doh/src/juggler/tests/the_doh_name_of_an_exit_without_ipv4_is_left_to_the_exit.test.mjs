// The request for the name of the DoH server of a context whose exit has no IPv4 leaves that name to the exit.
//
// Behind a SOCKS proxy necko resolves the name of the DoH server itself (bootstrapAddr gives an IPv4 literal) and asks the proxy for that
// literal; an exit without IPv4 refuses it, and the DoH of the session is dead. So for that ONE request the proxy filter answers with
// the proxy info of the session plus TRANSPARENT_PROXY_RESOLVES_HOST: necko hands the exit the name (SOCKS5 domain, SOCKS4a). Which
// request that is, and whether the exit of its context has IPv4, is the engine's to say (nsIJugglerExitReflex.trrServerNameGoesToTheExit);
// Juggler asks it and names no server. Every other request, and the DoH request of a context with IPv4, gets the proxy info it always got.
//
// The real NetworkObserver, TargetRegistry, BrowserContext and SessionRoute run here on stubs, with a model of the engine that applies
// ITS rule: trrServerNameGoesToTheExit(host, id) = the host is the DoH server and the exit of context `id` has no IPv4, where the exit
// of a context has IPv4 by StealthExitHasIPv4 (netwerk/base/StealthExitFamily.h): a context with an entry of its own with a proxy type
// in network.trr.stealth.roads has it when that entry has the token `v4`, any other has the fact of the launch. The roads are the ones
// the real TrrPrefs.js publishes for the state of the registry at the time of the question.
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

// A name the file does not define is undefined, so a test that needs it fails on its own assertion, not on a ReferenceError.
function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.map(n => `${n}: typeof ${n} === 'undefined' ? undefined : ${n}`).join(', ')} };`, scope);
  return scope.__names;
}

// The constants of nsIProxyInfo, read from the IDL itself: the test follows the number Mozilla gives, not a copy of it.
const idl = fs.readFileSync(path.join(ROOT, '..', 'netwerk/base/nsIProxyInfo.idl'), 'utf8');
function constant(name) {
  const m = idl.match(new RegExp(`const\\s+unsigned\\s+(?:short|long)\\s+${name}\\s*=\\s*([^;]+);`));
  assert.ok(m, `${name} is declared in nsIProxyInfo.idl`);
  const shift = m[1].trim().match(/^1\s*<<\s*(\d+)$/);
  return shift ? 1 << Number(shift[1]) : Number(m[1].trim());
}
const RESOLVES_HOST = constant('TRANSPARENT_PROXY_RESOLVES_HOST');
const nsIProxyInfo = {
  TRANSPARENT_PROXY_RESOLVES_HOST: RESOLVES_HOST,
  ALWAYS_TUNNEL_VIA_PROXY: constant('ALWAYS_TUNNEL_VIA_PROXY'),
  CARRIES_COHERENT_UDP: constant('CARRIES_COHERENT_UDP'),
};

const Cr = { NS_BINDING_ABORTED: 0x804b0002, NS_ERROR_FAILURE: 0x80004005 };
const Ci = {
  nsIProtocolProxyChannelFilter: {},
  nsIJugglerExitReflex: { name: 'nsIJugglerExitReflex' },
  nsIProxyInfo,
  nsITransportSecurityInfo: { TLS_VERSION_1: 1, TLS_VERSION_1_1: 2, TLS_VERSION_1_2: 3, TLS_VERSION_1_3: 4 },
};
const CONTRACT = '@mozilla.org/juggler/exit-reflex;1';
const DOH_HOST = 'doh.example';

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

// The real builder of the roads of the engine's prefs; the model of the engine below reads the entry of a context in them.
const { trrStateFor } = load('TrrPrefs.js', { Services: { prefs: {} }, URL }, ['trrStateFor']);

// The entry of the context in the roads (StealthRoadFrom with the own entry): its tokens when the key is the decimal id and the entry has
// a proxy type, null for any other context (a context without an entry of its own, the key `*` is not an id).
function ownEntryOf(userContextId, roads) {
  for (const entry of String(roads).split(';').filter(Boolean)) {
    const [key, tokens] = entry.split('=');
    if (key === String(userContextId) && tokens.split(',').some(token => ['http', 'socks4', 'socks5'].includes(token)))
      return tokens.split(',');
  }
  return null;
}

// The road of a command, as the commands carry it: the forms all accepted; the exit has IPv4 unless `v4` is false and IPv6 only when
// `v6` is true, or when it has no IPv4 (a road has a family: Juggler refuses one with none); `udp` 'coherent' is `whole`, anything else
// is `none`.
const roadOf = ({ v4, v6, udp } = {}) => ({
  forms: { name: 'accepted', address: 'accepted', port_80: 'accepted' },
  exit: { v4: v4 !== false, v6: v6 === true || v4 === false, udp: udp === 'coherent' ? 'whole' : 'none' },
});
const withRoad = (record, extra) => {
  const { v4, v6, udp, ...rest } = extra;
  return { ...record, road: roadOf({ v4, v6, udp }), ...rest };
};
const socks = (host, extra = {}) => withRoad({ type: 'socks', host, port: 1080, bypass: [], username: 'u', password: 'p' }, { udp: 'coherent', ...extra });
const socks4 = (host, extra = {}) => withRoad({ type: 'socks4', host, port: 1080, bypass: [] }, extra);
const http = (host, extra = {}) => withRoad({ type: 'http', host, port: 3128, bypass: [] }, extra);

// The session: the real SessionRoute on a proxy service that records every proxy info it builds, the real TargetRegistry with the
// service of the engine (`engine` says what it answers: a function of the host and the context asked, or a way to be missing/throw),
// and the real NetworkObserver, registered on it. The records of the contexts say whether the exit has IPv4: the engine of this test
// answers true for the DoH host and a context whose record says `v4 === false`, as the engine does from the list TrrPrefs.js publishes.
function session({ engine = 'present', launchHasIPv4 = true } = {}) {
  const built = [];
  const asked = [];
  const said = [];
  const route = load('SessionRoute.js', {
    Math, TextEncoder, btoa, String, Array,
    Cc: {
      '@mozilla.org/network/protocol-proxy-service;1': { getService: () => ({
        newProxyInfoWithAuth: (...args) => { const info = { args }; built.push(info); return info; },
      }) },
      '@mozilla.org/security/hash;1': { createInstance: () => ({ init() {}, update() {}, finish: () => '' }) },
    },
    Ci: { nsIProxyInfo, nsICryptoHash: { SHA256: 3 }, nsIInterfaceRequestor: {}, nsIAuthPrompt2: {}, nsICancelable: {} },
    ChromeUtils: { generateQI: () => ({}) },
  }, ['newProxyInfoFor', 'newProxyInfoForTheName', 'proxyForHost', 'proxyLeavesNamesToTheExit']);
  let registry = null;
  const service = {
    observeLaunchExit() { return Promise.resolve(false); },
    observeContextExit() { return Promise.resolve(false); },
    declareLaunchUdpRoad() { return Promise.resolve(true); },
    declareContextUdpRoad() { return Promise.resolve(true); },
    // StealthTrrServerNameGoesToTheExit: the DoH server, and an exit of the context without IPv4 (StealthExitHasIPv4).
    trrServerNameGoesToTheExit(host, userContextId) {
      asked.push([host, userContextId]);
      if (engine === 'throws')
        throw new Error('NS_ERROR_NOT_IMPLEMENTED');
      const { browserProxy, browserRoad, contexts } = registry._proxiesPresent();
      const own = ownEntryOf(userContextId, trrStateFor(browserProxy, browserRoad, contexts).roads);
      const hasIPv4 = own ? own.includes('v4') : launchHasIPv4;
      const goes = host === DOH_HOST && !hasIPv4;
      said.push(goes);
      return goes;
    },
  };
  let nextUserContextId = 20;
  const modules = {
    Helper,
    ...route,
    deriveRoad() {},
    GoneContexts: load('GoneContexts.js', {}, ['GoneContexts']).GoneContexts,
    ContextualIdentityService: { create: () => ({ userContextId: nextUserContextId++ }), remove() {}, getPublicIdentities: () => [] },
    ChannelEventSinkFactory: { getService: () => ({ registerCollector() {} }) },
    NetUtil: {},
    say() {},
    sayWhenHeldTooLong: () => {},
  };
  const reported = [];
  const { TargetRegistry, BrowserContext } = load('TargetRegistry.js', {
    Ci, Components: { results: Cr, utils: { reportError: e => reported.push(e) } },
    Cc: engine === 'missing' ? {} : { [CONTRACT]: { getService: iface => { assert.equal(iface, Ci.nsIJugglerExitReflex); return service; } } },
    ChromeUtils: { importESModule: () => modules, getAllDOMProcesses: () => [] },
    Services: {
      prefs: {},
      obs: { notifyObservers() {} },
      ppmm: { sharedData: { has: () => false, set() {}, delete() {}, flush() {} } },
    },
    NetUtil: {},
    dump: () => {},
    setTimeout,
    Date,
  }, ['TargetRegistry', 'BrowserContext']);
  registry = Object.create(TargetRegistry.prototype);
  registry._browserProxy = null;
  registry._browserRoad = null;
  registry._browserProxyDecided = false;
  registry._browserProxyListeners = [];
  registry._proxiesWithClashingAuthCacheKeys = new Set();
  registry._browserContextIdToBrowserContext = new Map();
  registry._userContextIdToBrowserContext = new Map();
  let filter = null;
  const { NetworkObserver } = load('NetworkObserver.js', {
    Components: { classes: { '@mozilla.org/network/protocol-proxy-service;1': { getService: () => ({
      registerChannelFilter: f => { filter = f; },
    }) } }, interfaces: Ci, utils: {}, results: Cr, manager: {},
                  Constructor: () => function () {} },
    ChromeUtils: { importESModule: () => modules, generateQI: () => () => {} },
    Services: { obs: { addObserver() {}, notifyObservers() {} } },
    dump: () => {},
  }, ['NetworkObserver']);
  new NetworkObserver(registry);
  registry.setNoBrowserProxy(roadOf());
  const newContext = (proxy) => {
    const context = new BrowserContext(registry, 'ctx-' + nextUserContextId, false);
    if (proxy)
      context.setProxy(proxy);
    return context;
  };
  // What the filter answers a channel of a request of a context.
  const DEFAULT = { default: true };
  const answer = (host, context) => {
    const answers = [];
    const channel = { URI: { host }, loadInfo: context === undefined ? null : { originAttributes: { userContextId: context.userContextId } } };
    filter.applyFilter(channel, DEFAULT, { onProxyFilterResult: info => answers.push(info) });
    assert.equal(answers.length, 1, `${host}: answered once`);
    return answers[0];
  };
  // The default context (id 0), as the registry's constructor makes it.
  const defaultContext = () => new BrowserContext(registry, undefined, false);
  built.length = 0;
  return { registry, newContext, defaultContext, answer, built, asked, said, reported, route };
}

const flagsOf = info => info.args[7];
const hasFlag = info => (flagsOf(info) & RESOLVES_HOST) !== 0;

test('a request that is not for the DoH server, of a context whose exit has no IPv4, gets the proxy info without the flag', () => {
  const { newContext, answer, route } = session();
  const record = socks('gw.example', { v4: false });
  const context = newContext(record);
  const info = answer('page.example', context);
  assert.equal(hasFlag(info), false);
  assert.equal(info, route.newProxyInfoFor(record), 'the proxy info the filter always gave');
});

test('the DoH request of a context whose exit has IPv4, or does not say, gets the proxy info without the flag', () => {
  const { newContext, answer, route } = session();
  for (const extra of [{ v4: true }, {}]) {
    const record = socks('gw.example', extra);
    const context = newContext(record);
    const info = answer(DOH_HOST, context);
    assert.equal(hasFlag(info), false, JSON.stringify(extra));
    assert.equal(info, route.newProxyInfoFor(record), JSON.stringify(extra));
  }
});

test('the DoH request of a context whose exit has no IPv4 gets the same proxy info with the one flag more', () => {
  const { newContext, answer, route, asked } = session();
  for (const make of [socks, socks4]) {
    const record = make('gw.example', { v4: false });
    const context = newContext(record);
    const plain = route.newProxyInfoFor(record);
    asked.length = 0;
    const info = answer(DOH_HOST, context);
    assert.deepEqual(asked, [[DOH_HOST, context.userContextId]], `${record.type}: the engine is asked about the host and the context of the channel`);
    assert.equal(hasFlag(info), true, `${record.type}: the flag`);
    assert.notEqual(info, plain);
    assert.deepEqual(info.args.slice(0, 7), plain.args.slice(0, 7), `${record.type}: endpoint, credentials, header, isolation key`);
    assert.equal(flagsOf(info), flagsOf(plain) | RESOLVES_HOST, `${record.type}: the other flags are the same`);
    assert.deepEqual(info.args.slice(8), plain.args.slice(8), `${record.type}: failover timeout and proxy`);
  }
});

test('the other flags of a SOCKS5 proxy with coherent UDP stay beside the one more', () => {
  const { newContext, answer } = session();
  const context = newContext(socks('gw.example', { v4: false, udp: 'coherent' }));
  assert.equal(flagsOf(answer(DOH_HOST, context)), nsIProxyInfo.CARRIES_COHERENT_UDP | RESOLVES_HOST);
  assert.equal(flagsOf(answer('page.example', context)), nsIProxyInfo.CARRIES_COHERENT_UDP);
});

test('two requests for the DoH name of the same record get the same object, built once', () => {
  const { newContext, answer, built } = session();
  const context = newContext(socks('gw.example', { v4: false }));
  built.length = 0;
  const first = answer(DOH_HOST, context);
  const second = answer(DOH_HOST, context);
  const third = answer(DOH_HOST, context);
  assert.equal(second, first);
  assert.equal(third, first);
  assert.equal(built.filter(hasFlag).length, 1, 'one proxy info with the flag, for three requests');
  assert.equal(built.length, 1, 'the plain one was built when the proxy was set, not again');
});

test('an http or https proxy is never asked of the engine and never has the flag: there the engine tunnels by name', () => {
  const { newContext, answer, asked, route } = session();
  for (const type of ['http', 'https']) {
    const record = { ...http('gw.example', { v4: false }), type };
    const context = newContext(record);
    asked.length = 0;
    const info = answer(DOH_HOST, context);
    assert.equal(hasFlag(info), false, type);
    assert.equal(info, route.newProxyInfoFor(record), type);
    assert.deepEqual(asked, [], `${type}: the engine is not asked`);
  }
});

test('the browser-wide proxy and a request with no context: the engine is asked about context 0 and the answer is followed', () => {
  const { registry, answer, asked, route } = session();
  const record = socks('gw.example');
  registry.setBrowserProxy(record);
  asked.length = 0;
  const info = answer(DOH_HOST, undefined);
  assert.deepEqual(asked, [[DOH_HOST, 0]]);
  assert.equal(hasFlag(info), false, 'the engine said no: no flag');
  assert.equal(info, route.newProxyInfoFor(record), 'the proxy of the browser, which is the one of context 0 here');
  // The same request, the exit of the launch without IPv4: the engine says yes for context 0, and the flag follows.
  const without = session({ launchHasIPv4: false });
  without.registry.setBrowserProxy(record);
  without.asked.length = 0;
  const flagged = without.answer(DOH_HOST, undefined);
  assert.deepEqual(without.asked, [[DOH_HOST, 0]]);
  assert.equal(hasFlag(flagged), true, 'the engine said yes: the flag');
  assert.equal(flagged.args[1], 'gw.example', 'the proxy of the browser');
});

// The proxy the filter answers for the DoH request is the one of the context the ENGINE decided on, and the flag is the engine's answer
// for that same context: one context per request, read by the filter and by the engine from the same place (userContextIdOf).
const hostOf = info => info.args[1];
const proxyHostOf = record => record ? record.host : 'no proxy';
function assertTheFilterFollowsTheEngine(label, { registry, asked, said }, info, expectedContextId) {
  assert.equal(asked.length, 1, `${label}: the engine is asked once for the request, it was asked ${JSON.stringify(asked)}`);
  const decidedOn = asked[0][1];
  assert.equal(decidedOn, expectedContextId, `${label}: the engine was asked about context ${decidedOn}, the request is of context ${expectedContextId}`);
  const record = registry.proxyRecordFor(decidedOn);
  assert.ok(record, `${label}: context ${decidedOn} has a proxy to leave by`);
  assert.equal(hostOf(info), record.host,
      `${label}: the filter gave ${hostOf(info)} and the engine decided on context ${decidedOn}, whose proxy is ${proxyHostOf(record)}`);
  assert.equal(hasFlag(info), said[0],
      `${label}: the filter gave ${hasFlag(info) ? 'the flag' : 'no flag'} and the engine said ${said[0]} for context ${decidedOn}, whose proxy is ${proxyHostOf(record)}`);
}

test('the DoH request gets from the filter the proxy of the context the engine decides on, the launch\'s included', async () => {
  // 1. a context with a proxy of its own whose exit has no IPv4 (the launch has a proxy too, another one).
  {
    const s = session();
    s.registry.setBrowserProxy(socks('launch.example'));
    const context = s.newContext(socks('ctx.example', { v4: false }));
    s.asked.length = 0;
    const info = s.answer(DOH_HOST, context);
    assertTheFilterFollowsTheEngine('1 own proxy, no IPv4', s, info, context.userContextId);
    assert.equal(s.said[0], true, '1: the engine says yes');
  }
  // 2. a context with a proxy of its own whose exit has IPv4.
  {
    const s = session({ launchHasIPv4: false });
    s.registry.setBrowserProxy(socks('launch.example'));
    const context = s.newContext(socks('ctx.example', { v4: true }));
    s.asked.length = 0;
    const info = s.answer(DOH_HOST, context);
    assertTheFilterFollowsTheEngine('2 own proxy, IPv4', s, info, context.userContextId);
    assert.equal(s.said[0], false, '2: the engine says no, whatever the launch has');
  }
  // 3 and 4. a context with no proxy of its own takes the proxy of the browser, and the engine decides with the fact of the launch.
  for (const launchHasIPv4 of [false, true]) {
    const s = session({ launchHasIPv4 });
    s.registry.setBrowserProxy(socks('launch.example'));
    const context = s.newContext(null);
    s.asked.length = 0;
    const info = s.answer(DOH_HOST, context);
    assertTheFilterFollowsTheEngine(`${launchHasIPv4 ? 4 : 3} no proxy of its own, the launch has${launchHasIPv4 ? '' : ' no'} IPv4`, s, info, context.userContextId);
    assert.equal(hostOf(info), 'launch.example');
    assert.equal(s.said[0], !launchHasIPv4, `${launchHasIPv4 ? 4 : 3}: the engine follows the launch`);
  }
  // 5, 6 and 5b. the default context (id 0) with a proxy of its own beside the one of the browser: a channel with no loadInfo, and
  // one with a loadInfo of context 0, are both context 0, for the filter as for the engine.
  for (const [label, own, loadInfo] of [
    ['5 default context, own proxy with IPv4, channel with no loadInfo', { v4: true }, false],
    ['5b default context, own proxy without IPv4, channel with no loadInfo', { v4: false }, false],
    ['6 default context, own proxy with IPv4, channel with loadInfo of context 0', { v4: true }, true],
    ['6b default context, own proxy without IPv4, channel with loadInfo of context 0', { v4: false }, true],
  ]) {
    const s = session({ launchHasIPv4: false });
    s.registry.setBrowserProxy(socks('launch.example'));
    const context = s.defaultContext();
    context.setProxy(socks('ctx.example', own));
    assert.equal(context.userContextId, 0);
    s.asked.length = 0;
    const info = s.answer(DOH_HOST, loadInfo ? context : undefined);
    assertTheFilterFollowsTheEngine(label, s, info, 0);
    assert.equal(hostOf(info), 'ctx.example', `${label}: the proxy of context 0 is the one the request leaves by`);
    assert.equal(s.said[0], own.v4 === false, `${label}: the engine follows the exit of context 0`);
  }
  // 7. a context that ended with a proxy of its own whose exit has no IPv4: its request in flight still has its proxy and its family.
  {
    const s = session();
    s.registry.setBrowserProxy(socks('launch.example'));
    const context = s.newContext(socks('ctx.example', { v4: false }));
    const id = context.userContextId;
    await context.destroy();
    assert.equal(s.registry.browserContextForUserContextId(id), undefined, '7: the context left the registry');
    s.asked.length = 0;
    const info = s.answer(DOH_HOST, { userContextId: id });
    assertTheFilterFollowsTheEngine('7 a context that ended', s, info, id);
    assert.equal(hostOf(info), 'ctx.example');
    assert.equal(s.said[0], true, '7: the engine says yes');
  }
});

test('a service that is missing, or throws, leaves the answer as it was and never turns the request direct', () => {
  for (const engine of ['missing', 'throws']) {
    const { newContext, answer, route, reported } = session({ engine });
    const record = socks('gw.example', { v4: false });
    const context = newContext(record);
    const info = answer(DOH_HOST, context);
    assert.equal(info, route.newProxyInfoFor(record), engine);
    assert.equal(hasFlag(info), false, engine);
    assert.equal(reported.length, engine === 'throws' ? 1 : 0, engine);
  }
});

test('the request is recognised by the engine alone: no name of a server and no pref is read in Juggler for it', () => {
  const registry = read('TargetRegistry.js');
  const from = registry.indexOf('  dohNameGoesToTheExit(');
  const body = registry.slice(from, registry.indexOf('\n  }\n', from));
  assert.match(body, /service\.trrServerNameGoesToTheExit\(channel\.URI\.host, userContextIdOf\(channel\)\)/);
  assert.doesNotMatch(body, /userContextIdOf\(channel\) \|\| 0/, 'no second reading of the context');
  const proxyInfo = registry.slice(registry.indexOf('  getProxyInfo('), registry.indexOf('\n  }\n', registry.indexOf('  getProxyInfo(')));
  assert.match(proxyInfo, /this\.proxyFor\(channel\.URI\.host, userContextIdOf\(channel\)\)/, 'the filter reads the context from the same function');
  assert.doesNotMatch(body, /network\.trr|getStringPref|Services\.prefs/);
  for (const file of ['NetworkObserver.js', 'SessionRoute.js', 'TargetRegistry.js'])
    assert.doesNotMatch(read(file), /network\.trr\.(uri|bootstrapAddr)/, file);
});
