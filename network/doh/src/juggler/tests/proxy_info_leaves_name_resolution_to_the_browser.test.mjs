// The proxy info of the session does NOT say "the proxy resolves the host".
// Names are resolved by Firefox itself (DNS over HTTPS through the session
// proxy, TRR mode 3 declared by the core) and the browser connects to the IP,
// as it does at home. A TRANSPARENT_PROXY_RESOLVES_HOST proxy would make
// necko hand the proxy a name and skip its own lookup.
//
// ONE request is the exception, and it is narrow: the request for the name of the DoH server of a context whose exit has no IPv4,
// behind a SOCKS proxy (newProxyInfoForTheName, asked by the filter only when the engine says it is that request: the filter
// itself is tested in the_doh_name_of_an_exit_without_ipv4_is_left_to_the_exit.test.mjs). Its proxy info is the same proxy with
// that one flag more; no other proxy info of the session has it.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'SessionRoute.js'), 'utf8');
// The constants of nsIProxyInfo, read from the IDL itself: the test follows the number Mozilla gives, not a copy of it.
const idl = fs.readFileSync(path.join(JUGGLER, '..', 'netwerk/base/nsIProxyInfo.idl'), 'utf8');
function constant(name) {
  const m = idl.match(new RegExp(`const\\s+unsigned\\s+(?:short|long)\\s+${name}\\s*=\\s*([^;]+);`));
  assert.ok(m, `${name} is declared in nsIProxyInfo.idl`);
  const shift = m[1].trim().match(/^1\s*<<\s*(\d+)$/);
  return shift ? 1 << Number(shift[1]) : Number(m[1].trim());
}
const TRANSPARENT_PROXY_RESOLVES_HOST = constant('TRANSPARENT_PROXY_RESOLVES_HOST');
const ALWAYS_TUNNEL_VIA_PROXY = constant('ALWAYS_TUNNEL_VIA_PROXY');

// The road of a proxy, as the commands carry it: the forms all accepted; the UDP of the exit is `whole` where the core said coherent.
const roadOf = udp => ({
  forms: { name: 'accepted', address: 'accepted', port_80: 'accepted' },
  exit: { v4: true, v6: false, udp: udp === 'coherent' ? 'whole' : 'none' },
});

function load(calls) {
  const code = source.replace(/^export function /gm, 'function ') +
      '\nthis.newProxyInfoFor = newProxyInfoFor;\nthis.newProxyInfoForTheName = typeof newProxyInfoForTheName === \'undefined\' ? undefined : newProxyInfoForTheName;';
  const context = {
    Math, TextEncoder, btoa, String, Array,
    Cc: {
      '@mozilla.org/network/protocol-proxy-service;1': { getService: () => ({
        newProxyInfoWithAuth: (...args) => { calls.push(args); return { args }; },
      }) },
      // nsICryptoHash, enough for the isolation key of an http proxy.
      '@mozilla.org/security/hash;1': { createInstance: () => {
        const h = crypto.createHash('sha256');
        return { init() {}, update(b, n) { h.update(Buffer.from(b.slice(0, n))); }, finish() { return h.digest('latin1'); } };
      } },
    },
    Ci: { nsIProxyInfo: { TRANSPARENT_PROXY_RESOLVES_HOST, ALWAYS_TUNNEL_VIA_PROXY }, nsICryptoHash: { SHA256: 3 } },
  };
  vm.createContext(context);
  vm.runInContext(code, context);
  return context.newProxyInfoFor;
}

// The same, with the proxy info of the one request that leaves the name to the proxy.
function loadBoth(calls) {
  const code = source.replace(/^export function /gm, 'function ') +
      '\nthis.newProxyInfoFor = newProxyInfoFor;\nthis.newProxyInfoForTheName = typeof newProxyInfoForTheName === \'undefined\' ? undefined : newProxyInfoForTheName;';
  const context = {
    Math, TextEncoder, btoa, String, Array,
    Cc: {
      '@mozilla.org/network/protocol-proxy-service;1': { getService: () => ({
        newProxyInfoWithAuth: (...args) => { calls.push(args); return { args }; },
      }) },
      '@mozilla.org/security/hash;1': { createInstance: () => {
        const h = crypto.createHash('sha256');
        return { init() {}, update(b, n) { h.update(Buffer.from(b.slice(0, n))); }, finish() { return h.digest('latin1'); } };
      } },
    },
    Ci: { nsIProxyInfo: { TRANSPARENT_PROXY_RESOLVES_HOST, ALWAYS_TUNNEL_VIA_PROXY, CARRIES_COHERENT_UDP: constant('CARRIES_COHERENT_UDP') },
          nsICryptoHash: { SHA256: 3 } },
  };
  vm.createContext(context);
  vm.runInContext(code, context);
  return context;
}

test('a SOCKS proxy is built with no flags, an HTTP or HTTPS proxy with the tunnel flag only, and none asks the proxy to resolve the host', () => {
  const calls = [];
  const newProxyInfoFor = load(calls);
  newProxyInfoFor({ type: 'socks', host: 'gw', port: 1080, username: 'u', password: 'p', road: roadOf() });
  newProxyInfoFor({ type: 'socks4', host: 'gw', port: 1080, road: roadOf() });
  newProxyInfoFor({ type: 'http', host: 'gw', port: 3128, road: roadOf() });
  newProxyInfoFor({ type: 'https', host: 'gw', port: 443, road: roadOf() });
  assert.equal(calls.length, 4);
  for (const args of calls) {
    assert.equal(args.length, 10, 'the signature of newProxyInfoWithAuth');
    assert.equal(args[7] & TRANSPARENT_PROXY_RESOLVES_HOST, 0, `${args[0]}: the proxy does not resolve the host`);
  }
  assert.deepEqual(calls.map((args) => [args[0], args[7]]),
      [['socks', 0], ['socks4', 0], ['http', ALWAYS_TUNNEL_VIA_PROXY], ['https', ALWAYS_TUNNEL_VIA_PROXY]], 'aFlags');
});

test('the credentials still travel with a SOCKS endpoint only', () => {
  const calls = [];
  const newProxyInfoFor = load(calls);
  newProxyInfoFor({ type: 'socks', host: 'gw', port: 1080, username: 'u', password: 'p', road: roadOf() });
  newProxyInfoFor({ type: 'http', host: 'gw', port: 3128, username: 'u', password: 'p', road: roadOf() });
  assert.deepEqual([calls[0][3], calls[0][4]], ['u', 'p']);
  assert.deepEqual([calls[1][3], calls[1][4]], ['', '']);
});

test('only the proxy info of the DoH name of an exit without IPv4 asks the proxy to resolve the host, and only for SOCKS', () => {
  const calls = [];
  const { newProxyInfoFor, newProxyInfoForTheName } = loadBoth(calls);
  assert.equal(typeof newProxyInfoForTheName, 'function', 'SessionRoute.js has no newProxyInfoForTheName: no proxy info that leaves the name to the proxy');
  const socks = { type: 'socks', host: 'gw', port: 1080, username: 'u', password: 'p', road: roadOf('coherent') };
  const socks4 = { type: 'socks4', host: 'gw4', port: 1080, road: roadOf() };
  const http = { type: 'http', host: 'gw', port: 3128, username: 'u', password: 'p', road: roadOf() };
  const https = { type: 'https', host: 'gw', port: 443, road: roadOf() };
  // The proxy info of a request is the one it always was, for every type, whatever was asked for the name before or after.
  for (const record of [socks, socks4, http, https]) {
    newProxyInfoForTheName(record);
    newProxyInfoFor(record);
  }
  assert.equal(calls.length, 6, 'one build for each proxy info: two for each SOCKS record, one for each of the others');
  const plain = calls.filter(args => (args[7] & TRANSPARENT_PROXY_RESOLVES_HOST) === 0);
  const flagged = calls.filter(args => (args[7] & TRANSPARENT_PROXY_RESOLVES_HOST) !== 0);
  assert.deepEqual(plain.map(args => args[0]).sort(), ['http', 'https', 'socks', 'socks4'], 'newProxyInfoFor never has the flag');
  assert.deepEqual(flagged.map(args => args[0]).sort(), ['socks', 'socks4'], 'the flag is on SOCKS and SOCKS4 only');
  // The one for the name of a proxy that is not SOCKS is the very proxy info the filter always gave.
  assert.equal(newProxyInfoForTheName(http), newProxyInfoFor(http), 'http: the same proxy info');
  assert.equal(newProxyInfoForTheName(https), newProxyInfoFor(https), 'https: the same proxy info');
  assert.notEqual(newProxyInfoForTheName(socks), newProxyInfoFor(socks), 'socks: another proxy info');
  assert.notEqual(newProxyInfoForTheName(socks4), newProxyInfoFor(socks4), 'socks4: another proxy info');
  assert.equal(calls.length, 6, 'nothing was built again');
});

test('the proxy info of the DoH name is the same proxy with the one flag more, built once per record', () => {
  for (const record of [
    { type: 'socks', host: 'gw', port: 1080, username: 'u', password: 'p', road: roadOf('coherent') },
    { type: 'socks', host: 'gw', port: 1080, road: roadOf() },
    { type: 'socks4', host: 'gw4', port: 1081, road: roadOf() },
  ]) {
    const calls = [];
    const { newProxyInfoFor, newProxyInfoForTheName } = loadBoth(calls);
    assert.equal(typeof newProxyInfoForTheName, 'function', 'SessionRoute.js has no newProxyInfoForTheName: no proxy info that leaves the name to the proxy');
    const plain = newProxyInfoFor(record);
    const named = newProxyInfoForTheName(record);
    assert.equal(calls.length, 2);
    assert.deepEqual(plain.args.slice(0, 7), named.args.slice(0, 7), `${record.type}: endpoint, credentials, header, isolation key`);
    assert.deepEqual(plain.args.slice(8), named.args.slice(8), `${record.type}: failover timeout and failover proxy`);
    assert.equal(named.args[7], plain.args[7] | TRANSPARENT_PROXY_RESOLVES_HOST, `${record.type}: the flags, and the one more`);
    assert.equal(plain.args[7] & TRANSPARENT_PROXY_RESOLVES_HOST, 0);
    assert.equal(newProxyInfoForTheName(record), named, 'asked again: the same object');
    assert.equal(newProxyInfoFor(record), plain, 'the other one is not replaced');
    assert.equal(calls.length, 2, 'nothing is built again');
  }
});

test('the flag that leaves a name to the proxy is written in one place of juggler: the one that builds the proxy info of the DoH name', () => {
  const where = [];
  for (const file of fs.readdirSync(JUGGLER)) {
    if (!/\.(js|mjs|jsm)$/.test(file))
      continue;
    // Comments excluded: what the engine does is in the code.
    const text = fs.readFileSync(path.join(JUGGLER, file), 'utf8').replace(/\/\*[\s\S]*?\*\//g, m => m.replace(/[^\n]/g, ' '))
        .replace(/\/\/[^\n]*/g, m => ' '.repeat(m.length));
    for (const m of text.matchAll(/RESOLVES_HOST/g))
      where.push([file, text.slice(0, m.index).match(/\n/g)?.length + 1]);
  }
  assert.deepEqual(where.map(([file]) => file), ['SessionRoute.js'], 'no other file of juggler names it');
  const lines = source.split('\n');
  const from = lines.findIndex(line => /^export function newProxyInfoForTheName\(/.test(line));
  const to = lines.findIndex((line, i) => i > from && /^}/.test(line));
  assert.ok(from >= 0 && to > from);
  assert.ok(where[0][1] - 1 > from && where[0][1] - 1 < to, 'inside newProxyInfoForTheName, and nowhere else of the file');
  const body = lines.slice(from, to).join('\n');
  assert.match(body, /proxyLeavesNamesToTheExit\(proxy\)/, 'and only for the types that carry names to the exit (SOCKS)');
  assert.match(source, /export function proxyLeavesNamesToTheExit\(proxy\) \{\n\s+return !!proxy && PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS\.has\(proxy\.type\);/);
  assert.match(source, /PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS = new Set\(\['socks', 'socks4'\]\)/);
});
