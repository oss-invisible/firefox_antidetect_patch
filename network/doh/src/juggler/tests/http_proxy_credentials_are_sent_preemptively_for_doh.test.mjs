// TRRServiceChannel has no auth provider, so the 407 on the DoH CONNECT is never
// answered; it sends the Proxy-Authorization of the nsIProxyInfo instead
// (TRRServiceChannel.cpp). So an http/https proxy with credentials carries a
// `Basic` header in its proxy info, built from the UTF-8 bytes of user:pass.
// SOCKS authenticates in its own handshake and keeps the header empty.
// Credentials are never printed here.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';
import { giveTheEngine } from './_exit_reflex.mjs';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'SessionRoute.js'), 'utf8');

// The road of a proxy record, as the commands carry it: the forms all accepted, IPv4 and no IPv6, no UDP.
const ROAD = {
  forms: { name: 'accepted', address: 'accepted', port_80: 'accepted' },
  exit: { v4: true, v6: false, udp: 'none' },
};

function load(calls) {
  const code = source.replace(/^export function /gm, 'function ') +
      '\nthis.newProxyInfoFor = newProxyInfoFor;';
  const context = {
    Math, TextEncoder, btoa, String, Uint8Array, Array,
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
    Ci: { nsIProxyInfo: { ALWAYS_TUNNEL_VIA_PROXY: 2 }, nsICryptoHash: { SHA256: 3 } },  // ALWAYS_TUNNEL_VIA_PROXY: nsIProxyInfo.idl, 1 << 1
  };
  // The engine answers for a SOCKS record (SessionRoute.js asks it); the road of these records accepts addresses on IPv4: no name goes to the proxy.
  giveTheEngine(context);
  vm.createContext(context);
  vm.runInContext(code, context);
  return context.newProxyInfoFor;
}

const AUTH_HEADER = 5; // aProxyAuthorizationHeader in newProxyInfoWithAuth
const basic = (s) => 'Basic ' + Buffer.from(s, 'utf8').toString('base64');

test('an http and an https proxy with credentials carry a Basic header', () => {
  const calls = [];
  const newProxyInfoFor = load(calls);
  newProxyInfoFor({ type: 'http', host: 'gw', port: 3128, road: ROAD, username: 'u', password: 'p' });
  newProxyInfoFor({ type: 'https', host: 'gw', port: 443, road: ROAD, username: 'u', password: 'p' });
  assert.equal(calls[0][AUTH_HEADER], basic('u:p'));
  assert.equal(calls[1][AUTH_HEADER], basic('u:p'));
  // The credentials themselves still stay out of the endpoint (necko refuses them).
  for (const args of calls)
    assert.deepEqual([args[3], args[4]], ['', '']);
});

test('no credentials, no header', () => {
  const calls = [];
  const newProxyInfoFor = load(calls);
  newProxyInfoFor({ type: 'http', host: 'gw', port: 3128, road: ROAD });
  newProxyInfoFor({ type: 'https', host: 'gw', port: 443, road: ROAD, username: '', password: '' });
  assert.equal(calls[0][AUTH_HEADER], '');
  assert.equal(calls[1][AUTH_HEADER], '');
});

test('a user without a password still sends user:', () => {
  const calls = [];
  load(calls)({ type: 'http', host: 'gw', port: 1, road: ROAD, username: 'u' });
  assert.equal(calls[0][AUTH_HEADER], basic('u:'));
});

test('SOCKS credentials travel in the handshake and the header stays empty', () => {
  const calls = [];
  const newProxyInfoFor = load(calls);
  newProxyInfoFor({ type: 'socks', host: 'gw', port: 1080, road: ROAD, username: 'u', password: 'p' });
  newProxyInfoFor({ type: 'socks4', host: 'gw', port: 1080, road: ROAD, username: 'u', password: 'p' });
  for (const args of calls) {
    assert.equal(args[AUTH_HEADER], '');
    assert.deepEqual([args[3], args[4]], ['u', 'p']);
  }
});

test('non-ASCII characters are encoded as UTF-8, not as Latin-1', () => {
  const calls = [];
  load(calls)({ type: 'http', host: 'gw', port: 1, road: ROAD, username: 'üser', password: 'pässwörd€' });
  const header = calls[0][AUTH_HEADER];
  assert.equal(header, basic('üser:pässwörd€'));
  const decoded = Buffer.from(header.slice('Basic '.length), 'base64');
  assert.equal(decoded.toString('utf8'), 'üser:pässwörd€');
});
