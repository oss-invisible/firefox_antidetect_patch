// One road, two derivations, one function.
//
// The three commands that decide a road (Browser.setBrowserProxy, Browser.setContextProxy, Browser.setNoBrowserProxy) carry a `road`
// (protocol/Protocol.js): the forms the proxy accepts and the families and the UDP of the exit. Nothing else says them: not `udp`, `v4`
// or `v6` of the command, which are gone. SessionRoute.deriveRoad is the ONE place that takes a `road` and gives both what the engine
// runs on for it: the entry of the roads pref (network.trr.stealth.roads, through TrrPrefs.js) and the proxy info (the UDP flag), so
// the two cannot say different things.
//
//   J1  a command with no `road`, with a missing field or with a value outside the enum is refused by the schema.
//   J2  deriveRoad writes exactly the string of the grammar and the UDP flag of the proxy info from the same `road` (change the road,
//       both change; a record has two proxy infos, the pages' and the DoH service channel's, and deriveRoad builds both); the entry of an ended context stays; a road with no family is refused before a pref is written; a road of a
//       proxy that no form was measured on (a name and an address both `unmeasured`) is valid, has no form token, and goes by name.
//
// The negative control of J1 is in the file: the schema of the commands before the `road` accepts a command without one. J2 is red on
// the code before: there deriveRoad does not exist and no pref carries a road.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { giveTheEngine } from './_exit_reflex.mjs';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = rel => fs.readFileSync(path.join(JUGGLER, rel), 'utf8');
const stripExports = source => source.replace(/^export /gm, '');

// ---- the schema of the commands ----

function loadProtocol() {
  const primitives = {};
  vm.createContext(primitives);
  vm.runInContext(stripExports(read('protocol/PrimitiveTypes.js')) + '\n;this.t = t; this.checkScheme = checkScheme;', primitives);
  const { t, checkScheme } = primitives;
  const scope = { ChromeUtils: { importESModule: () => ({ t }) } };
  vm.createContext(scope);
  vm.runInContext(stripExports(read('protocol/Protocol.js')) + '\n;this.protocol = protocol;', scope);
  return { t, checkScheme, methods: scope.protocol.domains.Browser.methods };
}

const FORMS = { name: 'accepted', address: 'accepted', port_80: 'accepted' };
const EXIT = { v4: true, v6: true, udp: 'whole' };
const road = (over = {}) => ({
  forms: { ...FORMS, ...(over.forms || {}) },
  exit: { ...EXIT, ...(over.exit || {}) },
});

const PROXY = { type: 'socks', host: 'gw.example', port: 1080, bypass: [] };
const COMMANDS = {
  'setBrowserProxy': () => ({ ...PROXY, road: road() }),
  'setContextProxy': () => ({ ...PROXY, browserContextId: 'ctx-1', road: road() }),
  'setNoBrowserProxy': () => ({ road: road() }),
};

function refusals(checkScheme, scheme, params) {
  const details = {};
  return checkScheme(scheme, params, details) ? null : details.error;
}

test('J1: each command that decides a road takes a `road` and accepts it', () => {
  const { checkScheme, methods } = loadProtocol();
  for (const [name, params] of Object.entries(COMMANDS))
    assert.equal(refusals(checkScheme, methods[name].params || {}, params()), null, name);
});

test('J1: no `road`, a missing field, a value outside the enum: each command is refused', () => {
  const { checkScheme, methods } = loadProtocol();
  const broken = {
    'no road': p => { delete p.road; },
    'no forms': p => { delete p.road.forms; },
    'no exit': p => { delete p.road.exit; },
    'no forms.name': p => { delete p.road.forms.name; },
    'no forms.address': p => { delete p.road.forms.address; },
    'no forms.port_80': p => { delete p.road.forms.port_80; },
    'no exit.v4': p => { delete p.road.exit.v4; },
    'no exit.v6': p => { delete p.road.exit.v6; },
    'no exit.udp': p => { delete p.road.exit.udp; },
    'a form outside the enum': p => { p.road.forms.name = 'maybe'; },
    'a form of the old vocabulary': p => { p.road.forms.address = true; },
    'udp outside the enum': p => { p.road.exit.udp = 'coherent'; },
    'a family that is not a boolean': p => { p.road.exit.v6 = 'yes'; },
    'a field the road does not have': p => { p.road.exit.v5 = true; },
  };
  for (const [name, make] of Object.entries(COMMANDS)) {
    for (const [what, mutate] of Object.entries(broken)) {
      const params = make();
      mutate(params);
      assert.notEqual(refusals(checkScheme, methods[name].params || {}, params), null, `${name}: ${what}`);
    }
  }
});

test('J1: `udp`, `v4` and `v6` are no longer fields of a command', () => {
  const { checkScheme, methods } = loadProtocol();
  for (const field of ['udp', 'v4', 'v6']) {
    for (const name of Object.keys(COMMANDS)) {
      const params = COMMANDS[name]();
      params[field] = field === 'udp' ? 'coherent' : true;
      assert.notEqual(refusals(checkScheme, methods[name].params || {}, params), null, `${name}: ${field}`);
    }
  }
});

test('J1, negative control: the schema before the `road` takes the commands without one', () => {
  const { t, checkScheme } = loadProtocol();
  const before = {
    setBrowserProxy: { type: t.Enum(['http', 'https', 'socks', 'socks4']), bypass: t.Array(t.String), host: t.String, port: t.Number,
      udp: t.Optional(t.Enum(['coherent', 'no', 'unmeasured'])) },
    setNoBrowserProxy: {},
  };
  assert.equal(refusals(checkScheme, before.setBrowserProxy, { ...PROXY }), null, 'a proxy with no road was a good command');
  assert.equal(refusals(checkScheme, before.setNoBrowserProxy, {}), null, 'no proxy took no parameter');
  const { methods } = loadProtocol();
  assert.notEqual(refusals(checkScheme, methods.setBrowserProxy.params, { ...PROXY }), null, 'now it is refused');
  assert.notEqual(refusals(checkScheme, methods.setNoBrowserProxy.params || {}, {}), null, 'now it is refused');
});

// ---- deriveRoad ----

const CARRIES_COHERENT_UDP = 4;
const ALWAYS_TUNNEL_VIA_PROXY = 2;
const ROADS = 'network.trr.stealth.roads';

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
    getStringPref: (name, fallback) => user.has(name) || fallback === undefined ? need(name) : fallback,
    setIntPref: (name, v) => { log.push(['set', name, v]); user.set(name, v); },
    setStringPref: (name, v) => { log.push(['set', name, v]); user.set(name, v); },
    setBoolPref: (name, v) => { log.push(['set', name, v]); user.set(name, v); },
    clearUserPref: name => { log.push(['clear', name]); user.delete(name); },
  };
}

// SessionRoute.js, TrrPrefs.js and GoneContexts.js as the engine loads them, on stubs: the proxy service records the flags it is given.
function world() {
  const infos = [];
  const prefs = fakePrefs();
  prefs.user.set('network.trr.uri', 'https://doh.example.test/dns-query');   // the core's declaration
  const modules = {};
  const Ci = { nsIProxyInfo: { CARRIES_COHERENT_UDP, ALWAYS_TUNNEL_VIA_PROXY, TRANSPARENT_PROXY_RESOLVES_HOST: 1 }, nsICryptoHash: {} };
  const Cc = {
    '@mozilla.org/network/protocol-proxy-service;1': { getService: () => ({
      newProxyInfoWithAuth: (type, host, port, user, pass, header, key, flags) => { const info = { type, host, flags }; infos.push(info); return info; },
    }) },
  };
  const ChromeUtils = { importESModule: url => modules[url.split('/').pop()] };
  const load = (file, scope, names) => {
    vm.createContext(scope);
    vm.runInContext(stripExports(read(file)) + `\n;this.__names = { ${names.join(', ')} };`, scope, { filename: file });
    return scope.__names;
  };
  modules['TrrPrefs.js'] = load('TrrPrefs.js', { Services: { prefs }, URL }, ['syncTrrPrefs', 'roadEntry']);
  modules['GoneContexts.js'] = load('GoneContexts.js', {}, ['GoneContexts']);
  // The engine answers for a SOCKS record (SessionRoute.js asks it when it builds a proxy info).
  const scope = { Cc, Ci, ChromeUtils, Services: { prefs }, Components: {}, Cr: {}, TextEncoder, btoa };
  giveTheEngine(scope);
  const { deriveRoad, newProxyInfoFor } = load('SessionRoute.js', scope, ['deriveRoad', 'newProxyInfoFor']);
  return { prefs, infos, deriveRoad, newProxyInfoFor, GoneContexts: modules['GoneContexts.js'].GoneContexts };
}

const proxy = (type, host, theRoad) => ({ type, host, port: 1080, bypass: [], road: theRoad });
const roadsOf = prefs => prefs.user.has(ROADS) ? prefs.user.get(ROADS) : undefined;

test('J2: a browser proxy, a context with an http proxy whose exit has no IPv6, an ended context: the string of the grammar', () => {
  const { prefs, deriveRoad, GoneContexts } = world();
  const browser = proxy('socks', 'gw.example', road());
  const httpOnly = proxy('http', 'ctx.example', road({ exit: { v6: false, udp: 'none' } }));
  const ended = proxy('socks4', 'old.example', road({ forms: { address: 'refused', port_80: 'unmeasured' }, exit: { udp: 'none' } }));
  GoneContexts.keep(9, ended);
  // Given in the order of the registry, not of the ids: the string is the same.
  deriveRoad(browser, browser.road, [{ userContextId: 7, proxy: httpOnly }, ...GoneContexts.entries()], prefs);
  assert.equal(roadsOf(prefs),
      '*=socks5,name,address,port80,v4,v6,udp;7=http,name,address,port80,v4;9=socks4,name,v4,v6');
  assert.equal(prefs.user.get('network.trr.exclude-etc-hosts'), false);
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'ctx.example,gw.example,old.example');
  assert.equal(prefs.log.at(-1)[1], ROADS, 'roads is written last when a proxy is present');
});

test('J2: the type token follows the type of the proxy: http and https, socks, socks4', () => {
  const { prefs, deriveRoad } = world();
  const contexts = ['http', 'https', 'socks', 'socks4'].map((type, i) =>
      ({ userContextId: i + 1, proxy: proxy(type, `p${i}.example`, road({ exit: { udp: 'none' } })) }));
  deriveRoad(null, road(), contexts, prefs);
  const entry = type => `=${type},name,address,port80,v4,v6`;
  assert.equal(roadsOf(prefs), [`*=name,address,port80,v4,v6,udp`, `1${entry('http')}`, `2${entry('http')}`, `3${entry('socks5')}`, `4${entry('socks4')}`].join(';'));
});

test('J2: the UDP flag of the proxy info and the udp token come from the same road, and both change with it', () => {
  const { prefs, infos, deriveRoad } = world();
  const whole = proxy('socks', 'gw.example', road({ exit: { udp: 'whole' } }));
  deriveRoad(whole, whole.road, [], prefs);
  // Two proxy infos for the record, the pages' and the DoH service channel's: both carry the UDP flag, and no name flag (the road accepts addresses on IPv4).
  assert.deepEqual(infos.map(info => info.flags), [CARRIES_COHERENT_UDP, CARRIES_COHERENT_UDP]);
  assert.match(roadsOf(prefs), /,udp$/);
  const none = proxy('socks', 'gw.example', road({ exit: { udp: 'none' } }));
  deriveRoad(none, none.road, [], prefs);
  assert.deepEqual(infos.map(info => info.flags), [CARRIES_COHERENT_UDP, CARRIES_COHERENT_UDP, 0, 0]);
  assert.doesNotMatch(roadsOf(prefs), /udp/);
});

test('J2: an http proxy never carries the UDP flag, and its entry still says what its exit does', () => {
  const { prefs, infos, deriveRoad } = world();
  const http = proxy('http', 'gw.example', road({ exit: { udp: 'whole' } }));
  deriveRoad(http, http.road, [], prefs);
  assert.deepEqual(infos.map(info => info.flags), [ALWAYS_TUNNEL_VIA_PROXY, ALWAYS_TUNNEL_VIA_PROXY], 'the pages\' proxy info and the DoH service channel\'s: the same flags, and the engine is never asked for an http record');
  assert.equal(roadsOf(prefs), '*=http,name,address,port80,v4,v6,udp');
});

test('J2: the families come from the road: one family, and a context without IPv4', () => {
  const { prefs, deriveRoad } = world();
  const only6 = proxy('socks', 'a.example', road({ exit: { v4: false } }));
  deriveRoad(null, road({ exit: { v6: false, udp: 'none' } }), [{ userContextId: 3, proxy: only6 }], prefs);
  assert.equal(roadsOf(prefs), '*=name,address,port80,v4;3=socks5,name,address,port80,v6,udp');
});

test('J2: the direct line is an entry with no type, and a proxy that goes away leaves it', () => {
  const { prefs, deriveRoad } = world();
  const browser = proxy('socks', 'gw.example', road());
  deriveRoad(browser, browser.road, [], prefs);
  assert.ok(prefs.user.has('network.trr.excluded-domains'));
  deriveRoad(null, road(), [], prefs);
  assert.equal(roadsOf(prefs), '*=name,address,port80,v4,v6,udp', 'the road of the home line');
  assert.equal(prefs.user.has('network.trr.excluded-domains'), false, 'no proxy: the exclusions are cleared');
  assert.equal(prefs.user.has('network.trr.exclude-etc-hosts'), false);
  assert.equal(prefs.log.filter(entry => entry[1] === ROADS).length, 2, 'roads written once for each state');
});

test('J2: with no proxy the roads pref goes first and the rest is cleared after it', () => {
  const { prefs, deriveRoad } = world();
  const browser = proxy('socks', 'gw.example', road());
  deriveRoad(browser, browser.road, [], prefs);
  prefs.log.length = 0;
  deriveRoad(null, road(), [], prefs);
  assert.deepEqual(prefs.log.map(entry => entry[1]), [ROADS, 'network.trr.exclude-etc-hosts', 'network.trr.excluded-domains']);
});

test('J2: nothing known, no entry: the pref has no user value; and the same state writes nothing', () => {
  const { prefs, deriveRoad } = world();
  deriveRoad(null, null, [], prefs);
  assert.equal(prefs.user.has(ROADS), false);
  assert.deepEqual(prefs.log, []);
  const browser = proxy('socks', 'gw.example', road());
  deriveRoad(browser, browser.road, [], prefs);
  const written = prefs.log.length;
  deriveRoad(browser, browser.road, [], prefs);
  assert.equal(prefs.log.length, written, 'a call with the same state is silent');
});

test('J2: the entry of a context that ended stays, and the context is the one GoneContexts kept', () => {
  const { prefs, deriveRoad, GoneContexts } = world();
  const own = proxy('socks', 'ctx.example', road({ exit: { udp: 'none' } }));
  deriveRoad(null, road(), [{ userContextId: 7, proxy: own }], prefs);
  assert.match(roadsOf(prefs), /;7=socks5,name,address,port80,v4,v6$/);
  GoneContexts.keep(7, own);   // the context ends: it leaves the live ones and its record stays
  deriveRoad(null, road(), GoneContexts.entries(), prefs);
  assert.match(roadsOf(prefs), /;7=socks5,name,address,port80,v4,v6$/);
  assert.equal(prefs.user.get('network.trr.excluded-domains'), 'ctx.example');
});

test('J2: a road with no family is refused, and no pref is written', () => {
  const { prefs, deriveRoad } = world();
  const noFamily = road({ exit: { v4: false, v6: false } });
  const bad = proxy('socks', 'gw.example', noFamily);
  assert.throws(() => deriveRoad(bad, noFamily, [], prefs), /no family/);
  assert.throws(() => deriveRoad(null, noFamily, [], prefs), /no family/, 'the direct line too');
  assert.throws(() => deriveRoad(null, road(), [{ userContextId: 4, proxy: bad }], prefs), /no family/, 'a context too');
  assert.deepEqual(prefs.log, []);
});

test('J2: a road of a proxy with neither a name nor an address accepted is the road nothing was measured on: valid, no form token, goes by name; one of them is enough; the direct line needs none; a family is still needed', () => {
  // The core could not measure the exit: every form is `unmeasured` (the wire need not tell it from `refused`). The engine sends the
  // NAME to the proxy, as the retail does, so the road is not refused: the entry has the type and the families and no form token.
  const direct = road({ forms: { name: 'refused', address: 'unmeasured', port_80: 'refused' } });
  for (const unaccepted of ['unmeasured', 'refused']) {
    const { prefs, deriveRoad } = world();
    const forms = { name: unaccepted, address: unaccepted, port_80: unaccepted };
    const noForm = proxy('socks', 'gw.example', road({ forms, exit: { v6: false, udp: 'none' } }));
    deriveRoad(noForm, noForm.road, [], prefs);
    assert.equal(roadsOf(prefs), '*=socks5,v4', `${unaccepted}: the browser`);
    const inContext = proxy('http', 'ctx.example', road({ forms: { ...forms, port_80: 'accepted' }, exit: { v6: false, udp: 'none' } }));
    deriveRoad(null, direct, [{ userContextId: 4, proxy: inContext }], prefs);
    assert.equal(roadsOf(prefs), '*=v4,v6,udp;4=http,port80,v4', `${unaccepted}: a context`);
  }
  // The family stays mandatory for such a road, and the refusal writes nothing.
  {
    const { prefs, deriveRoad } = world();
    const noFamily = road({ forms: { name: 'unmeasured', address: 'unmeasured', port_80: 'unmeasured' }, exit: { v4: false, v6: false } });
    const bad = proxy('socks', 'gw.example', noFamily);
    assert.throws(() => deriveRoad(bad, noFamily, [], prefs), /no family/);
    assert.throws(() => deriveRoad(null, direct, [{ userContextId: 4, proxy: bad }], prefs), /no family/);
    assert.deepEqual(prefs.log, []);
  }
  const { prefs, deriveRoad } = world();
  for (const forms of [{ name: 'accepted', address: 'refused' }, { name: 'refused', address: 'accepted' }]) {
    const ok = proxy('socks', 'gw.example', road({ forms: { ...forms, port_80: 'refused' } }));
    deriveRoad(ok, ok.road, [], prefs);
  }
  const line = road({ forms: { name: 'refused', address: 'unmeasured', port_80: 'refused' } });
  deriveRoad(null, line, [], prefs);
  assert.equal(roadsOf(prefs), '*=v4,v6,udp');
});

test('J2: a refused command leaves the prefs as they were, and a pref that fails half way is rolled back', () => {
  const { prefs, deriveRoad } = world();
  const first = proxy('socks', 'gw.example', road());
  deriveRoad(first, first.road, [], prefs);
  const before = new Map(prefs.user);
  const noFamily = road({ exit: { v4: false, v6: false } });
  assert.throws(() => deriveRoad(proxy('socks', 'x.example', noFamily), noFamily, [], prefs));
  assert.deepEqual([...prefs.user], [...before]);
  // The last write fails: the two before it are put back.
  const second = proxy('socks', 'other.example', road({ exit: { v6: false } }));
  const setString = prefs.setStringPref;
  prefs.setStringPref = (name, value) => { if (name === ROADS) throw new Error('NS_ERROR_FAILURE'); setString(name, value); };
  assert.throws(() => deriveRoad(second, second.road, [], prefs), /NS_ERROR_FAILURE/);
  assert.deepEqual([...prefs.user], [...before]);
});
