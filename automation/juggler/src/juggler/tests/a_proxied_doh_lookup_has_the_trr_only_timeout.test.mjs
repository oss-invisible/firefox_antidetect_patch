// A lookup of a proxied context is a per-request TRR_ONLY request while the DoH
// service stays in global mode 0. TRRService::GetRequestTimeout picks the long
// TRR-only timeout (network.trr.request_timeout_mode_trronly_ms, 30 s) only when
// the GLOBAL mode is 3; in mode 0 it fell through to network.trr.request_timeout_ms
// (1500 ms in Mozilla's file). A DoH request through a SOCKS or HTTP proxy adds the
// proxy's handshakes to the DoH server's own, so it timed out at 1.5 s and, being
// fail-closed, ended as NS_ERROR_UNKNOWN_HOST: a name that does not resolve on a
// slow proxy road.
//
// The series used to work around it by raising the default of
// network.trr.request_timeout_ms to 30000. That left a second value of Mozilla's
// pref in the build. Now the timeout of a proxied lookup is Mozilla's own trronly
// branch of GetRequestTimeout, reached by the MODE OF THE REQUEST: TRR::SendHTTPRequest
// opens a StealthRequestTRRModeScope on its record, and inside that scope
// StealthRequestResolverMode(mMode) answers MODE_TRRONLY for a request of a context
// with a proxy. Both prefs keep Mozilla's values and Mozilla's lines.
//
// A request with no time of its own, on a road with a proxy, is given one by StealthTRRApplyContext: the time of a lookup of the
// mode 2 where the connection goes by name or can fall back to it (a DoH that goes mute does not hold the road), half the trronly
// time where it needs the address (two rounds, the HTTPS record and the address).
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8');

// The block of one pref in StaticPrefList.yaml: from its "- name:" line to the
// blank line that ends it.
function declaration(name) {
  const text = read('modules/libpref/init/StaticPrefList.yaml');
  const start = text.indexOf(`\n- name: ${name}\n`);
  assert.ok(start >= 0, `${name} is declared`);
  const end = text.indexOf('\n\n', start + 1);
  return text.slice(start + 1, end);
}

function valueLine(name) {
  const lines = declaration(name).split('\n').filter(l => /^  value:/.test(l));
  assert.equal(lines.length, 1, `${name} has one value line`);
  return lines[0];
}

function valueOf(name) {
  const m = valueLine(name).match(/^  value: (\d+)\b/);
  assert.ok(m, `${name} has a plain number as its value`);
  return Number(m[1]);
}

// The body of a function: from its signature to the closing brace in column 0.
function bodyOf(file, signature) {
  const text = read(file);
  const start = text.indexOf(signature);
  assert.ok(start >= 0, `${signature} is in ${file}`);
  const end = text.indexOf('\n}\n', start);
  assert.ok(end >= 0, `${signature} ends`);
  return text.slice(start, end + 2);
}

test('premise: GetRequestTimeout is Mozilla\'s except the mode it asks', () => {
  const body = bodyOf('netwerk/dns/TRRService.cpp', 'uint32_t TRRService::GetRequestTimeout() {');
  // The first branch: the mode of the request, then Mozilla's own trronly return.
  assert.ok(body.startsWith(
    'uint32_t TRRService::GetRequestTimeout() {\n' +
    '  if (StealthRequestResolverMode(mMode) == nsIDNSService::MODE_TRRONLY) {  // STEALTH-HOOK(network/doh)\n' +
    '    return StaticPrefs::network_trr_request_timeout_mode_trronly_ms();\n'),
    'the first branch asks the mode of the request and returns Mozilla\'s trronly timeout');
  // Only that one line carries a hook; the rest is Mozilla's.
  assert.equal(body.split('\n').filter(l => l.includes('STEALTH-HOOK')).length, 1);
  // The last return is Mozilla's request_timeout_ms.
  assert.match(body, /\n  return StaticPrefs::network_trr_request_timeout_ms\(\);\n\}\n?$/);
  // Neither the strict fallback nor the Android rollout branch is reached with
  // the defaults of this build.
  assert.match(declaration('network.trr.strict_native_fallback'), /value: false/);
});

test('premise: GetRequestTimeout has no reader of network.trr.request_timeout_ms beside it but the two of the session, each on its own condition', () => {
  // StealthTRRRequest.cpp gives that short time only to a request whose road goes by name or can fall back to it: a proxied lookup
  // that needs the address is never cut at 1.5 s. StealthTRRWarm.cpp gives the confirmation of the DoH of a road the timeout of the lookups of Mozilla (not the
  // 6000 of Mozilla's confirmation); its gtest (TestStealthTRRWarm.cpp) holds the value it passes. Any other reader is red.
  const dir = path.join(TREE, 'netwerk', 'dns');
  const readers = fs.readdirSync(dir)
    .filter(f => /\.(cpp|h)$/.test(f))
    .filter(f => fs.readFileSync(path.join(dir, f), 'utf8').includes('network_trr_request_timeout_ms()'));
  assert.deepEqual(readers, ['StealthTRRRequest.cpp', 'StealthTRRWarm.cpp', 'TRRService.cpp']);
  const request = read('netwerk/dns/StealthTRRRequest.cpp');
  assert.equal(request.split('network_trr_request_timeout_ms()').length - 1, 1);
  assert.match(request, /if \(aTimeoutMs && !\*aTimeoutMs\) \{[\s\S]*?if \(road && road->mProxy != StealthRouteProxy::kNone\) \{[\s\S]*?\*aTimeoutMs =\s+route\.mNameFallback \|\| route\.mNameToProxy\s+\? StaticPrefs::network_trr_request_timeout_ms\(\)\s+: StaticPrefs::network_trr_request_timeout_mode_trronly_ms\(\) \/ 2;/);
});

test('the TRR request opens the scope of the mode of its record', () => {
  const body = bodyOf('netwerk/dns/TRR.cpp', 'nsresult TRR::SendHTTPRequest() {');
  const lines = body.split('\n');
  assert.equal(lines[1], '  StealthRequestTRRModeScope trrScope(mRec);  // STEALTH-HOOK(network/doh)',
    'the scope is the first line of the body');
});

test('both timeout prefs have the values of Mozilla, on lines without a hook', () => {
  // The tag of Mozilla, 9a2dc53c36, modules/libpref/init/StaticPrefList.yaml:16242
  // has "value: 1500" for network.trr.request_timeout_ms.
  assert.equal(valueLine('network.trr.request_timeout_ms'), '  value: 1500');
  assert.equal(valueOf('network.trr.request_timeout_ms'), 1500);
  assert.doesNotMatch(valueLine('network.trr.request_timeout_ms'), /STEALTH-HOOK/);
  assert.equal(valueLine('network.trr.request_timeout_mode_trronly_ms'), '  value: 30000');
  assert.doesNotMatch(valueLine('network.trr.request_timeout_mode_trronly_ms'), /STEALTH-HOOK/);
});

test('neither timeout pref is declared by us anywhere else', () => {
  for (const name of ['network\\.trr\\.request_timeout_ms', 'network\\.trr\\.request_timeout_mode_trronly_ms']) {
    const pref = new RegExp(name);
    for (const file of ['modules/libpref/init/StealthPrefs.js', 'modules/libpref/init/StealthPrefList.yaml'])
      assert.doesNotMatch(read(file), pref, file);
    for (const file of ['modules/libpref/init/all.js', 'browser/app/profile/firefox.js'])
      assert.doesNotMatch(read(file), pref, file);
  }
});
