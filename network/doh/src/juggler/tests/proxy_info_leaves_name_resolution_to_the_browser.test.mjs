// The proxy info of the session does NOT say "the proxy resolves the host".
// Names are resolved by Firefox itself (DNS over HTTPS through the session
// proxy, TRR mode 3 declared by the core) and the browser connects to the IP,
// as it does at home. A TRANSPARENT_PROXY_RESOLVES_HOST proxy would make
// necko hand the proxy a name and skip its own lookup.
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

function load(calls) {
  const code = source.replace(/^export function /gm, 'function ') +
      '\nthis.newProxyInfoFor = newProxyInfoFor;';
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

test('a SOCKS proxy is built with no flags, an HTTP or HTTPS proxy with the tunnel flag only, and none asks the proxy to resolve the host', () => {
  const calls = [];
  const newProxyInfoFor = load(calls);
  newProxyInfoFor({ type: 'socks', host: 'gw', port: 1080, username: 'u', password: 'p' });
  newProxyInfoFor({ type: 'socks4', host: 'gw', port: 1080 });
  newProxyInfoFor({ type: 'http', host: 'gw', port: 3128 });
  newProxyInfoFor({ type: 'https', host: 'gw', port: 443 });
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
  newProxyInfoFor({ type: 'socks', host: 'gw', port: 1080, username: 'u', password: 'p' });
  newProxyInfoFor({ type: 'http', host: 'gw', port: 3128, username: 'u', password: 'p' });
  assert.deepEqual([calls[0][3], calls[0][4]], ['u', 'p']);
  assert.deepEqual([calls[1][3], calls[1][4]], ['', '']);
});

test('juggler never asks for the proxy to resolve the host', () => {
  for (const file of fs.readdirSync(JUGGLER)) {
    if (!/\.(js|mjs|jsm)$/.test(file))
      continue;
    assert.doesNotMatch(fs.readFileSync(path.join(JUGGLER, file), 'utf8'),
        /RESOLVES_HOST/, file);
  }
});
