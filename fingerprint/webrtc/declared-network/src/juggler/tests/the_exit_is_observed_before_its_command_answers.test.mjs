// The first observation of an exit. The IPv6 address a STUN binding answers on an exit is kept for that exit
// (dom/media/webrtc/transport/StealthExitStun.h; it is no part of the IPv6 host address of a PeerConnection, which is the address its
// road carries): the engine asks once per exit, when Juggler decides the exit, and the command that decided it answers after the
// answer or the end of the wait, so that no page starts before. The three commands are Browser.setBrowserProxy, Browser.setNoBrowserProxy and Browser.setContextProxy.
//
// The real TargetRegistry and BrowserContext run here on stubs, with a service of the engine (nsIJugglerExitReflex) that a test
// settles when it wants. What the C++ decides (which exit has a road, where it runs) is asserted by the gtests of the suite
// StealthDeclaredNetwork; here, that the commands wait for the promise, that a refusal and a rollback are the same as before, that an
// observation that fails is no failure of the command, and that the pieces of the two sides name the same things.
//
// Red on the old code: the commands answered at once, and no service was asked.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const TREE = path.join(ROOT, '..');
const read = rel => fs.readFileSync(path.join(ROOT, rel), 'utf8');
const readTree = rel => fs.readFileSync(path.join(TREE, rel), 'utf8');

function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope);
  return scope.__names;
}

const Cr = { NS_BINDING_ABORTED: 0x804b0002, NS_ERROR_FAILURE: 0x80004005 };
const Ci = { nsIProtocolProxyChannelFilter: {}, nsIJugglerExitReflex: { name: 'nsIJugglerExitReflex' } };
const CONTRACT = '@mozilla.org/juggler/exit-reflex;1';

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

// The road of a command, as the three carry it: the forms all accepted; `v6` (the IPv6 address of the exit, or null) and `udp` ('coherent'
// is `whole`) are the IPv6 and the UDP of the exit, as the tests of this file say them.
const roadOf = ({ v6, udp } = {}) => ({
  forms: { name: 'accepted', address: 'accepted', port_80: 'accepted' },
  exit: { v4: true, v6: v6 === undefined ? null : v6, udp: udp === 'coherent' ? 'whole' : 'none' },
});
const proxy = (host, extra = {}) => {
  const { v6, udp, ...rest } = { udp: 'coherent', ...extra };
  return { type: 'socks', host, port: 1080, bypass: [], road: roadOf({ v6, udp }), ...rest };
};

const tick = () => new Promise(resolve => setImmediate(resolve));

function deferred() {
  let resolve;
  let reject;
  const promise = new Promise((res, rej) => { resolve = res; reject = rej; });
  return { promise, resolve, reject };
}

// The service of the engine: records what it is asked, and answers what `answer()` gives (a promise a test settles, or a value).
function fakeService(answer) {
  const calls = [];
  const service = {
    observeLaunchExit(info) { calls.push(['launch', info]); return answer(); },
    observeContextExit(info, hasIPv6) { calls.push(['context', info, hasIPv6]); return answer(); },
    // The road of the UDP of a PeerConnection (the_udp_road_is_declared_where_juggler_decides_it.test.mjs asks about it): not what this
    // file is about, so it is delivered at once and not counted in `calls`.
    declareLaunchUdpRoad() { return Promise.resolve(true); },
    declareContextUdpRoad() { return Promise.resolve(true); },
    // The connection to the DoH server of a context (nsIJugglerExitReflex.warmTheDoHOfAContext): not what this file is about, nothing to do.
    warmTheDoHOfAContext() {},
    // The confirmation of the DoH of a road: not what this file is about, confirmed at once.
    confirmTheDoHOfAContext() { return Promise.resolve(true); },
  };
  return { calls, Cc: { [CONTRACT]: { getService: iface => { assert.equal(iface, Ci.nsIJugglerExitReflex); return service; } } } };
}

// A registry and a context, with the state the constructor sets. `syncFails` makes the publication of the proxies throw, as the
// real one does when a pref cannot be written (the rollback).
function session(Cc, { syncFails = false } = {}) {
  const reported = [];
  const infoOf = new Map();
  const modules = {
    Helper,
    deriveRoad() { if (syncFails) throw new Error('NS_ERROR_FAILURE'); },
    GoneContexts: load('GoneContexts.js', {}, ['GoneContexts']).GoneContexts,
    ContextualIdentityService: { create: () => ({ userContextId: 11 }), remove() {}, getPublicIdentities: () => [] },
    newProxyInfoFor: p => {
      if (!p || p.type === 'refused')
        throw new Error('NS_ERROR_NOT_IMPLEMENTED');
      if (!infoOf.has(p))
        infoOf.set(p, { proxyInfoOf: p.host });
      return infoOf.get(p);
    },
    proxyForHost: (record, host) => !record || record.bypass.some(s => host.endsWith(s)) ? null : record,
  };
  const { TargetRegistry, BrowserContext } = load('TargetRegistry.js', {
    Ci, Cc, Components: { results: Cr, utils: { reportError: e => reported.push(e) } },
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
  const registry = Object.create(TargetRegistry.prototype);
  registry._browserProxy = null;
  registry._browserProxyDecided = false;
  registry._browserProxyListeners = [];
  registry._proxiesWithClashingAuthCacheKeys = new Set();
  registry._browserContextIdToBrowserContext = new Map();
  registry._userContextIdToBrowserContext = new Map();
  const context = new BrowserContext(registry, 'context-1', false);
  return { registry, context, reported, infoOf };
}

// Whether a promise has settled, without waiting for it.
async function settled(promise) {
  let done = false;
  promise.then(() => { done = true; }, () => { done = true; });
  await tick();
  return done;
}

test('Browser.setBrowserProxy answers after the observation of the exit of its proxy, not before', async () => {
  const wait = deferred();
  const { calls, Cc } = fakeService(() => wait.promise);
  const { registry, infoOf } = session(Cc);
  const record = proxy('gw.example');
  const answer = registry.setBrowserProxy(record);
  assert.equal(registry.browserProxyDecided, true, 'the road is decided in this turn, as before');
  assert.equal(registry._browserProxy, record);
  assert.deepEqual(calls, [['launch', infoOf.get(record)]], 'the exit of the launch is asked, with the info of the proxy');
  assert.equal(await settled(answer), false, 'the command has not answered: the binding has not');
  wait.resolve(true);
  assert.equal(await answer, undefined, 'it answers with no value: the protocol result is empty');
  assert.equal(await settled(answer), true);
});

test('Browser.setNoBrowserProxy asks for the direct road of this machine and answers after it', async () => {
  const wait = deferred();
  const { calls, Cc } = fakeService(() => wait.promise);
  const { registry } = session(Cc);
  const answer = registry.setNoBrowserProxy(roadOf());
  assert.equal(registry.browserProxyDecided, true);
  assert.deepEqual(calls, [['launch', null]], 'no proxy info: the direct road');
  assert.equal(await settled(answer), false);
  wait.resolve(true);
  assert.equal(await answer, undefined);
});

test('Browser.setContextProxy asks for the exit of the proxy of the context with its v6 and answers after it', async () => {
  // The exit has IPv6 when its `v6` is an address (a string); null, an absent one and a boolean (the old contract) are no address.
  for (const [v6, expected] of [['2001:db8::1', true], [null, false], [undefined, false], [true, false]]) {
    const wait = deferred();
    const { calls, Cc } = fakeService(() => wait.promise);
    const { context, infoOf } = session(Cc);
    const record = proxy('ctx.example', v6 === undefined ? {} : { v6 });
    const answer = context.setProxy(record);
    assert.deepEqual(calls, [['context', infoOf.get(record), expected]], `v6 ${String(v6)}`);
    assert.equal(await settled(answer), false, `v6 ${String(v6)}: waits`);
    wait.resolve(false);
    assert.equal(await answer, undefined);
  }
});

test('an exit that is not observed answers at once: the engine says so with a promise that is settled', async () => {
  // The decision (no IPv6, a proxy that carries no UDP, no server in the list) is the C++'s, so the registry asks and the answer is a
  // promise already settled with false. The command is not held a turn longer than the answer.
  const { calls, Cc } = fakeService(() => Promise.resolve(false));
  const { registry, context } = session(Cc);
  for (const answer of [registry.setBrowserProxy(proxy('gw.example', { type: 'http', udp: undefined })),
    registry.setNoBrowserProxy(roadOf()), context.setProxy(proxy('ctx.example'))]) {
    assert.equal(await settled(answer), true);
  }
  assert.equal(calls.length, 3);
});

test('a build with no such service observes nothing, and the commands answer at once', async () => {
  for (const Cc of [{}, { [CONTRACT]: undefined }, { [CONTRACT]: { getService() { throw new Error('NS_ERROR_NO_INTERFACE'); } } }]) {
    const { registry, context, reported } = session(Cc);
    for (const answer of [registry.setBrowserProxy(proxy('gw.example')), registry.setNoBrowserProxy(roadOf()), context.setProxy(proxy('ctx.example'))])
      assert.equal(await settled(answer), true);
    assert.equal(reported.length, 0, 'an absent service is not an error to report');
  }
});

test('a binding that fails is no failure of the command: the road stays decided, the failure is reported, the command answers', async () => {
  for (const answer of [() => Promise.reject(new Error('binding failed')), () => { throw new Error('the service threw'); }]) {
    const { Cc } = fakeService(answer);
    const { registry, context, reported } = session(Cc);
    const record = proxy('gw.example');
    await registry.setBrowserProxy(record);
    assert.equal(registry._browserProxy, record, 'the proxy of the browser is kept');
    await context.setProxy(proxy('ctx.example'));
    assert.ok(context._proxy, 'the proxy of the context is kept');
    assert.equal(reported.length, 2, 'both failures are reported, not swallowed');
  }
});

test('a refusal and a rollback are as before: a throw in the turn of the call, and nobody is asked', async () => {
  const wait = deferred();
  const { calls, Cc } = fakeService(() => wait.promise);
  {
    const { registry, context } = session(Cc);
    assert.throws(() => registry.setBrowserProxy(proxy('gw.example', { type: 'refused' })), /NS_ERROR_NOT_IMPLEMENTED/);
    assert.throws(() => context.setProxy(proxy('ctx.example', { type: 'refused' })), /NS_ERROR_NOT_IMPLEMENTED/);
    assert.equal(registry.browserProxyDecided, false);
  }
  {
    const { registry, context } = session(Cc, { syncFails: true });
    assert.throws(() => registry.setBrowserProxy(proxy('gw.example')), /NS_ERROR_FAILURE/);
    assert.equal(registry._browserProxy, null, 'rolled back');
    assert.equal(registry.browserProxyDecided, false, 'not decided');
    assert.throws(() => registry.setNoBrowserProxy(roadOf()), /NS_ERROR_FAILURE/);
    assert.throws(() => context.setProxy(proxy('ctx.example')), /NS_ERROR_FAILURE/);
    assert.equal(context._proxy, null, 'rolled back');
  }
  assert.deepEqual(calls, [], 'no exit was observed for a road that was not decided');
});

test('the three handlers return the promise of the registry, with no await of their own', () => {
  const handler = read('protocol/BrowserHandler.js');
  const body = name => {
    const start = handler.indexOf(`['Browser.${name}']`);
    return handler.slice(start, handler.indexOf('\n  }\n', start));
  };
  assert.match(body('setBrowserProxy'), /return this\._targetRegistry\.setBrowserProxy\(\{/);
  assert.match(body('setNoBrowserProxy'), /return this\._targetRegistry\.setNoBrowserProxy\(road\);/);
  assert.match(body('setContextProxy'), /return browserContext\.setProxy\(\{/);
  for (const name of ['setBrowserProxy', 'setNoBrowserProxy', 'setContextProxy'])
    assert.doesNotMatch(body(name), /\bawait\b/, name);
});

test('the registry asks the service in the commands that decide an exit, after the decision, and nowhere else', () => {
  const text = read('TargetRegistry.js');
  assert.equal(text.match(/observeExit\(/g).length, 4, 'the definition and the three calls');
  const between = (from, to) => text.slice(text.indexOf(from), text.indexOf(to, text.indexOf(from)));
  const browser = between('  setBrowserProxy(proxy) {', '  setNoBrowserProxy(road) {');
  assert.ok(browser.indexOf('this._decideRoad(') > 0);
  assert.ok(browser.indexOf('this._decideRoad(') < browser.indexOf('return Promise.all([observeExit(proxy, false), declared, confirmed])'));
  const none = between('  setNoBrowserProxy(road) {', '  _decideRoad(proxy, road, doh) {');
  assert.ok(none.indexOf('this._decideRoad(') > 0);
  assert.ok(none.indexOf('this._decideRoad(') < none.indexOf('return Promise.all([observeExit(null, false), declared])'));
  const context = between('  setProxy(proxy) {', '  setIgnoreHTTPSErrors(');
  assert.ok(context.indexOf('_updateProxiesWithSameAuthCacheAndDifferentCredentials()') < context.indexOf('return Promise.all([observeExit(proxy, true), declared, confirmed])'));
  assert.equal(text.match(/@mozilla\.org\/juggler\/exit-reflex;1/g).length, 1, 'the contract is written once');
});

// ---------------------------------------------------------------------------------------------------------------------------------
// The two sides name the same things.

test('the contract, the interface and its methods are the same in the IDL, the registration and the registry', () => {
  const idl = readTree('juggler/exitreflex/nsIJugglerExitReflex.idl');
  const conf = readTree('juggler/exitreflex/components.conf');
  assert.match(conf, /'contract_ids': \['@mozilla\.org\/juggler\/exit-reflex;1'\]/);
  assert.match(conf, /'type': 'nsIJugglerExitReflex'/);
  assert.match(idl, /interface nsIJugglerExitReflex : nsISupports/);
  assert.match(idl, /Promise observeLaunchExit\(in nsIProxyInfo aProxy\);/);
  assert.match(idl, /Promise observeContextExit\(in nsIProxyInfo aProxy, in boolean aHasIPv6\);/);
  const registry = read('TargetRegistry.js');
  assert.match(registry, /service\.observeContextExit\(info, typeof proxy\.road\.exit\.v6 === 'string'\)/);
  assert.match(registry, /service\.observeLaunchExit\(info\)/);
  assert.match(read('moz.build'), /if CONFIG\["MOZ_WEBRTC"\]:[\s\S]*DIRS \+= \["exitreflex"\]/);
  const cid = /'cid': '\{([0-9a-f-]+)\}'/.exec(conf)[1];
  const uuid = /uuid\(([0-9a-f-]+)\)/.exec(idl)[1];
  assert.notEqual(cid, uuid, 'a class id is not an interface id');
});

test('the request to the socket process is declared, received and answered in one shape', () => {
  const ipdl = readTree('netwerk/ipc/PSocketProcess.ipdl');
  const line = ipdl.split('\n').find(l => l.includes('StealthObserveExit'));
  assert.ok(line, 'the message is declared');
  assert.match(line, /async StealthObserveExit\(nsCString aServers, bool aRelay, nsCString aHost, int32_t aPort, nsCString aUser, nsCString aPass\) returns \(bool aObserved\);/);
  assert.match(line, /STEALTH-HOOK\(fingerprint\/webrtc\/declared-network\)/);
  const child = readTree('netwerk/ipc/SocketProcessChild.h').split('\n').find(l => l.includes('RecvStealthObserveExit'));
  assert.ok(child, 'the receiver is declared');
  assert.match(child, /StealthObserveExitResolver&& aResolve\);\s+\/\/ STEALTH-HOOK\(fingerprint\/webrtc\/declared-network\)/);
  const impl = readTree('netwerk/socket/nsSOCKSUDPIOLayer.cpp');
  assert.match(impl, /IPCResult SocketProcessChild::RecvStealthObserveExit\(/);
  assert.match(impl, /StealthExitObserveHere\(plan, aServers,/);
  // The parent sends it, to the socket process the ICE contexts live in, and says the key of the exit by the credentials it sends.
  const parent = readTree('dom/media/webrtc/transport/StealthExitStunIpc.cpp');
  assert.match(parent, /SendStealthObserveExit\(servers, aPlan\.mRoad == StealthExitRoad::Relay, aPlan\.mHost, aPlan\.mPort, aPlan\.mUser,/);
  assert.match(parent, /nsSOCKSUDPIOLayerSocketProcessMakesTheIceSockets\(\)/);
});

test('the pref is declared once, in our list and our group, and the build knows the group', () => {
  const yaml = readTree('modules/libpref/init/StealthPrefList.yaml');
  assert.equal(yaml.match(/^- name: stealthfox\.network\.exit_stun_servers$/gm).length, 1);
  assert.match(yaml, /- name: stealthfox\.network\.exit_stun_servers\n  type: DataMutexString\n  value: ""\n  mirror: always/);
  assert.match(readTree('modules/libpref/moz.build'), /pref_groups \+= \["juggler", "stealthfox"\]  # STEALTH-HOOK\(platform\/prefs\)/);
  assert.match(readTree('dom/media/webrtc/transport/StealthExitStun.cpp'), /StaticPrefs::stealthfox_network_exit_stun_servers\(\)/);
  // Mozilla does not declare it.
  assert.doesNotMatch(readTree('modules/libpref/init/StaticPrefList.yaml'), /stealthfox\.network\.exit_stun_servers/);
  assert.doesNotMatch(readTree('modules/libpref/init/all.js'), /stealthfox\.network\.exit_stun_servers/);
});

test('the binding reads nothing of the host: a STUN request on a socket of ICE, with nICEr\'s own client and no connect', () => {
  const code = readTree('dom/media/webrtc/transport/StealthExitStun.cpp').replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
  assert.match(code, /nr_stun_client_ctx_create\(/);
  assert.match(code, /nr_stun_client_start\(started->mClient, NR_STUN_CLIENT_MODE_BINDING_REQUEST_NO_AUTH,/);
  assert.match(code, /nr_stun_client_process_response\(/);
  assert.match(code, /class StealthExitStunSocket final : public NrSocket/);
  assert.match(code, /PR_SetNetAddr\(PR_IpAddrAny, PR_AF_INET6, 0, &naddr\)/, 'the IPv6 wildcard, port 0');
  assert.match(code, /nsSOCKSUDPIOLayerPushOnUnbornSocket\(fd_, mProxy\)/, 'the relay is the layer of the PeerConnections\' sockets');
  assert.match(code, /StealthExitReflexSet\(mKey, mapped\)/);
  // No connect-and-getsockname, no adapter, no interface list, no resolver: the host is not asked.
  for (const forbidden of [/\bPR_Connect\b/, /\bconnect\s*\(/, /GetAdaptersAddresses/, /getifaddrs/, /nr_stun_get_addrs/, /\bPR_GetHostByName\b/,
    /nsIDNSService/, /\bPR_EnumerateHostEnt\b/])
    assert.doesNotMatch(code, forbidden, String(forbidden));
  // The times are nICEr's: no timer of its own in this unit.
  for (const forbidden of [/NS_NewTimer/, /nsITimer/, /PR_Sleep/, /\bretransmi/i, /\bRTO\b\s*=/])
    assert.doesNotMatch(code, forbidden, String(forbidden));
});

test('no pref of the PeerConnections is named or copied: the ICE globals come from Mozilla\'s own path, and the servers are asked at once', () => {
  // Every file of ours that holds the observation: none names a media.peerconnection.ice.* pref, so none can drift from the values
  // jsapi/MediaTransportHandler.cpp (GetGlobalConfig) gives nICEr.
  const files = ['dom/media/webrtc/transport/StealthExitStun.h', 'dom/media/webrtc/transport/StealthExitStun.cpp',
    'dom/media/webrtc/transport/StealthExitStunIpc.cpp', 'dom/media/webrtc/jsapi/StealthExitStunIceGlobals.cpp', 'netwerk/socket/nsSOCKSUDPIOLayer.cpp',
    'juggler/exitreflex/nsJugglerExitReflex.cpp', 'juggler/TargetRegistry.js'];
  for (const file of files)
    assert.doesNotMatch(readTree(file), /media\.peerconnection\.ice\./, file);
  assert.doesNotMatch(readTree('dom/media/webrtc/transport/StealthExitStun.cpp'), /InitializeGlobals|GlobalConfig/, 'nothing here makes the globals');
  // They are made by the init of a transport handler, and the binding is queued behind it.
  const ipc = readTree('dom/media/webrtc/jsapi/StealthExitStunIceGlobals.cpp');
  assert.match(ipc, /sHandler = MediaTransportHandler::Create\(\);/);
  assert.ok(ipc.indexOf('MediaTransportHandler::Create()') < ipc.indexOf('StealthExitStunAfterInit'), 'the dispatch to the socket transport service is behind the init');
  assert.doesNotMatch(readTree('dom/media/webrtc/transport/StealthExitStunIpc.cpp'), /MediaTransportHandler/, 'dom/media/webrtc/transport/StealthExitStunIpc.cpp names MediaTransportHandler, and transport/ is compiled without the include paths of libwebrtc, so the build breaks. '
    + 'Fix: ask for the ICE globals through dom/media/webrtc/jsapi/StealthExitStunIceGlobals.cpp, the only unit that sees libwebrtc, and keep this file free of the name. '
    + 'Rule: docs/decisions/repo-04-every-failure-says-where-what-fix-rule.md (the form of this message: where, what, fix, rule; no decision of the series names the include paths of transport/)');
  const mozilla = readTree('dom/media/webrtc/jsapi/MediaTransportHandler.cpp');
  assert.ok(mozilla.indexOf('InitMain(target)') > 0 && mozilla.indexOf('InitSts(shutdownHandler, config, target)') > 0, 'the init of Mozilla is as the order says');
  assert.match(mozilla, /NrIceCtx::InitializeGlobals\(aConfig\);/);
  // The binding does not run without them: it checks, and says no observation.
  assert.match(readTree('dom/media/webrtc/transport/StealthExitStun.cpp'), /if \(!NR_reg_initted\(\)\) \{[\s\S]*?Finish\(false\);/);
  // Every server at once: one client for each, none after another.
  const code = readTree('dom/media/webrtc/transport/StealthExitStun.cpp').replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
  assert.match(code, /for \(const StealthExitStunServer& server : mServers\) \{[\s\S]*?nr_stun_client_start\(/);
  assert.doesNotMatch(code, /mNext/, 'no cursor over the servers');
});

test('the command stops waiting at an event of nICEr\'s client, the fifth transmit, and the observation goes on after it', () => {
  const stun = readTree('dom/media/webrtc/transport/StealthExitStun.cpp');
  // The socket of the binding counts the sends of the clients per server, and tells the binding at the fifth one: the answer is false then.
  assert.match(stun, /static constexpr uint32_t kTransmitThatEndsTheCommandWait = 5;/);
  assert.match(stun, /int sendto\(const void\* aMsg, size_t aLen, int aFlags, const nr_transport_addr\* aTo\) override \{\s+const int r = NrSocket::sendto\(/);
  assert.match(stun, /\+\+\*count == kTransmitThatEndsTheCommandWait && mOnFifth/);
  assert.match(stun, /socket->WhenTheFifthTransmitIsMade\(\[this\] \{ Answer\(false\); \}\);/);
  // The answer is one and the binding does not end with it: only Finish cleans up, and it is called by the end of the clients or an address.
  const answer = stun.slice(stun.indexOf('  void Answer(bool aObserved) {'), stun.indexOf('  void Finish(bool aObserved) {'));
  assert.match(answer, /if \(mAnswered\) \{\s+return;\s+\}/);
  assert.doesNotMatch(answer, /Finish\(|nr_stun_client|nr_socket_destroy/, 'the answer stops nothing');
  // No time of ours decides the end of the wait of the command: no timer and no count of milliseconds in the binding, and none of the
  // numbers of the schedule written by hand (the limit, the last resort of the parent, is computed from the registry of nICEr).
  const code = stun.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
  assert.doesNotMatch(code, /StealthExitStunCommandWaitMs|WaitAfterTransmits/);
  assert.doesNotMatch(code, /\b(1500|11100|1600|3200)\b/, 'no time written by hand');
  // The parent: the answer of the process that observes, a rejection (false), and a guard it can be given; nothing else ends the wait.
  const ipc = readTree('dom/media/webrtc/transport/StealthExitStunIpc.cpp');
  assert.match(ipc, /\[answer\]\(mozilla::ipc::ResponseRejectReason\) \{ answer\(false\); \}/);
  assert.match(ipc, /aGuard\(\[settle\] \{ settle->Resolve\(false\); \}\);/);
  assert.doesNotMatch(ipc, /StealthExitStunCommandWaitMs/);
  // The production guard is the last resort of a process that never answers: a timer of the whole limit of nICEr's client, in one place.
  assert.equal(ipc.match(/StealthExitStunLimitMs\(\)/g).length, 1);
  assert.match(ipc, /void StealthExitStunLimitGuard\(std::function<void\(\)>&& aFire\) \{[\s\S]*?StealthExitStunLimitMs\(\)/);
  assert.match(readTree('dom/media/webrtc/transport/StealthExitStun.h'), /StealthExitGuard&& aGuard = StealthExitStunLimitGuard\)/);
  // One function holds the schedule, with its source.
  assert.equal(stun.match(/uint32_t StealthExitStunLimitMs\(\) \{/g).length, 1);
  assert.match(stun, /stun_client_ctx\.cpp's:[\s\S]*?= 11100 ms\./);
});

test('a connection whose road carries no IPv6 address of its exit says so in the log at a level a diagnosis log keeps', () => {
  const reflex = readTree('dom/media/webrtc/transport/StealthExitReflex.cpp');
  assert.match(reflex, /r_log\(NR_LOG_STUN, LOG_ERR,\s+"Stealth: the road of this connection carries no IPv6 address of its exit: no IPv6 host address"\)/);
  assert.doesNotMatch(reflex, /LOG_DEBUG,\s+"Stealth: the road of this connection carries no IPv6 address/);
});

test('an exit with no road for UDP is observed by nobody and answers at once', () => {
  // The decision is the one of the PeerConnections' own UDP (PcUdpProxy::KindFor): only no proxy and a SOCKS5 measured coherent have a road.
  const stun = readTree('dom/media/webrtc/transport/StealthExitStun.cpp');
  assert.match(stun, /net::PcUdpProxy::KindFor\(NS_OK, aProxy, &info\)/);
  assert.match(stun, /case net::PcUdpProxy::Kind::Resolving:\s+case net::PcUdpProxy::Kind::Blocked:\s+break;/);
  const ipc = readTree('dom/media/webrtc/transport/StealthExitStunIpc.cpp');
  assert.match(ipc, /if \(aPlan\.mRoad == StealthExitRoad::None \|\| StealthExitStunServersFrom\(aServers\)\.IsEmpty\(\)\) \{\s+return GenericPromise::CreateAndResolve\(false, __func__\);/);
  // KindFor: a SOCKS5 proxy is a road only with the flag, any other type is none.
  const kind = readTree('netwerk/socket/StealthPcUdpProxy.cpp');
  assert.match(kind, /type\.EqualsLiteral\("socks"\) && \(flags & nsIProxyInfo::CARRIES_COHERENT_UDP\)/);
  assert.match(kind, /else if \(!type\.EqualsLiteral\("direct"\)\) \{\s+kind = Kind::Blocked;/);
});
