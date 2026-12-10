// IPv6 is ONE fact, and it is the exit's: the fact of the context a connection belongs to.
//
// The core declares the host network in STEALTHFOX_WEBRTC_NETWORK (the launch's
// fact, read with the one parser nr_stealth_declared_has_ipv6); Juggler lists
// the contexts whose proxy exit has no IPv6 (network.trr.stealth.contexts-without-ipv6).
// StealthContextHasIPv6 (StealthExitFamily.cpp) is the fact, and it is read where
// the retail Firefox receives the answer from the OS: the connect of a TCP socket,
// the bind of the UDP socket of HTTP/3 and the family of a DNS lookup. A pref
// (network.dns.disableIPv6) is not that fact: the Happy Eyeballs code ignores it
// and takes the IPv6 addresses from the ipv6hint of an HTTPS record, so a page
// went over IPv4 while HTTP/3 went over IPv6. Nothing writes the pref, and
// nsIOService has no hook for it.
//
// Source guards (the C++ is compiled and run by the candidate's gtest filter,
// suite StealthDeclaredNetwork): nothing of ours writes or reads the pref, the
// three readers of the fact are the three entries, and the accessor is the
// parser's own answer.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8');
const NETWORK = 'dom/media/webrtc/transport/nr_stealth_network';

// The text of a function from its signature to the closing brace at column 0.
function body(text, signature) {
  const from = text.indexOf(signature);
  assert.ok(from >= 0, signature);
  return text.slice(from, text.indexOf('\n}\n', from) + 3);
}

const withoutComments = text => text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');

test('nothing writes network.dns.disableIPv6 (juggler, prefs files, the engine)', () => {
  const files = [
    'modules/libpref/init/StealthPrefs.js',
    'modules/libpref/init/StealthPrefList.yaml',
    'modules/libpref/init/all.js',
    'modules/libpref/greprefs.js',
    'browser/app/profile/firefox.js',
  ];
  for (const rel of files)
    assert.doesNotMatch(read(rel), /disableIPv6/, rel);
  const juggler = [];
  const walk = dir => {
    for (const entry of fs.readdirSync(path.join(TREE, dir), { withFileTypes: true })) {
      if (entry.name === 'tests') continue;
      const rel = dir + '/' + entry.name;
      if (entry.isDirectory()) walk(rel);
      else if (/\.(js|mjs|jsm|cpp|h)$/.test(entry.name)) juggler.push(rel);
    }
  };
  walk('juggler');
  for (const rel of juggler)
    assert.doesNotMatch(read(rel), /disableIPv6/, rel);
});

test('in the C++ sources outside tests no code of ours names the pref and nothing writes it', () => {
  const out = execFileSync('git', ['grep', '-lF', 'network.dns.disableIPv6', '--',
    '*.cpp', '*.h', '*.mm', '*.js', '*.mjs', '*.sys.mjs', '*.yaml', ':!*/test/*', ':!*/tests/*', ':!*test*.js'],
  { cwd: TREE, encoding: 'utf8' });
  // The declaration of the pref and the list of prefs the socket process follows: Mozilla's.
  assert.deepEqual(out.trim().split('\n').sort(), [
    'modules/libpref/init/StaticPrefList.yaml',
    'netwerk/base/nsIOService.cpp',
  ]);
  // A writer is a SetBool of THIS pref: its literal name, or a kPref variable, in a file that names the pref (the list just
  // asserted is every file that does). The SetBool(kPref, ...) of other prefs, in files that never name this one, are not writers.
  const writers = out.trim().split('\n')
    .filter(rel => /\.(cpp|h|mm)$/.test(rel) && /SetBool\(\s*(kPref|"network\.dns\.disableIPv6")/.test(read(rel)));
  assert.deepEqual(writers, []);
  // Nothing of ours reads the StaticPref either: the DNS family, the connect and the UDP bind ask the fact of the exit.
  for (const rel of ['netwerk/base/StealthExitFamily.cpp', 'netwerk/base/StealthIPv6Literal.cpp', 'netwerk/dns/StealthSessionResolver.cpp'])
    assert.doesNotMatch(withoutComments(read(rel)), /network_dns_disableIPv6/, rel);
});

test('the accessor of the launch is the parser\'s own answer, with no second reading of the string', () => {
  const text = read(NETWORK + '.cpp');
  assert.match(text, /extern "C" int nr_stealth_declared_has_ipv6\(/);
  assert.match(read(NETWORK + '.h'), /int nr_stealth_declared_has_ipv6\(const char\* decl, int\* has\);/);
  // The fact of the launch calls it and reads nothing of the string itself.
  const impl = read('netwerk/base/StealthExitFamily.cpp');
  const launch = body(impl, 'bool StealthLaunchHasIPv6From(const char* aDeclaration) {');
  assert.match(launch, /nr_stealth_declared_has_ipv6\(aDeclaration, &has\)/);
  assert.doesNotMatch(launch, /strstr|strcmp|strchr|"v6"/);
  assert.equal((impl.match(/getenv\(/g) || []).length, 1);
});

test('nsIOService has no hook of the declared network: the hook is gone with the pref it wrote', () => {
  const text = read('netwerk/base/nsIOService.cpp');
  assert.doesNotMatch(text, /StealthApplyDeclared|StealthIPv6Literal|nr_stealth_network/);
  assert.doesNotMatch(text, /STEALTH-HOOK\(fingerprint\/webrtc\/declared-network\)/);
  assert.match(text, /nsresult nsIOService::Init\(\) \{\n  SSLTokensCache::Init\(\);\n/);
  assert.doesNotMatch(read('netwerk/base/StealthIPv6Literal.h'), /StealthApplyDeclaredNetwork/);
  assert.doesNotMatch(read('netwerk/base/StealthIPv6Literal.cpp'), /StealthApplyDeclaredNetwork|XRE_IsParentProcess/);
});

test('the fact of the exit is read at three entries, each by the context of its own', () => {
  // TCP: the friend of the transport reads the transport's user context.
  assert.match(read('netwerk/base/StealthIPv6Literal.cpp'), /StealthContextHasIPv6\(aTransport->mOriginAttributes\.mUserContextId\)/);
  // UDP: the connection's own attributes.
  assert.match(read('netwerk/base/StealthIPv6Literal.cpp'), /StealthContextHasIPv6\(info->GetOriginAttributes\(\)\.mUserContextId\)/);
  // DNS: the attributes of the lookup, for the standard lookup that asks for no family.
  const dns = read('netwerk/dns/StealthSessionResolver.cpp');
  const apply = body(dns, 'void StealthApplySessionFlags(const nsACString& aHost,');
  assert.match(apply, /aType == nsIDNSService::RESOLVE_TYPE_DEFAULT && \*aAf != PR_AF_INET/);
  assert.match(apply, /StealthLookupFamily\(\*aAf, aType,\s+StealthContextHasIPv6\(aAttrs\.mUserContextId\)\)/);
  const family = body(dns, 'uint16_t StealthLookupFamily(uint16_t aAf, uint16_t aType, bool aExitHasIPv6) {');
  assert.match(family, /!aExitHasIPv6 && aType == nsIDNSService::RESOLVE_TYPE_DEFAULT &&\s+aAf != PR_AF_INET/);
  assert.match(family, /return PR_AF_INET;/);
  // The same answer as nsDNSService::GetAFForLookup gives with the pref (PR_AF_INET), for the same lookups (type default).
  const service = read('netwerk/dns/nsDNSService2.cpp');
  assert.match(service, /\(type != RESOLVE_TYPE_DEFAULT\) \? 0 : GetAFForLookup\(hostname, flags\)/);
  assert.match(body(service, 'uint16_t nsDNSService::GetAFForLookup('), /disableIPv6\(\) \|\|\s+\(flags & RESOLVE_DISABLE_IPV6\)\) \{\n    return PR_AF_INET;/);
});

test('the gtests run the table of the fact, of the connect, of the UDP peer and of the lookup family', () => {
  const lit = read('netwerk/test/gtest/TestStealthIPv6Literal.cpp');
  assert.match(lit, /TEST\(StealthDeclaredNetwork, TheConnectFailsWithTheRealErrorAndSendsNothing\)/);
  assert.match(lit, /TEST\(StealthDeclaredNetwork, AnHttp3PeerOnIPv6IsRefusedWhenTheExitHasNoIPv6\)/);
  const fact = read('netwerk/test/gtest/TestStealthExitFamily.cpp');
  assert.match(fact, /TEST\(StealthDeclaredNetwork, TheExitOfAContextIsTheProxysOrTheLaunchs\)/);
  const res = read('netwerk/test/gtest/TestStealthSessionResolver.cpp');
  assert.match(res, /TEST\(TestStealthSessionResolver, TheFamilyOfALookupIsTheExitsWhenItHasNoIPv6\)/);
  assert.match(res, /TEST\(TestStealthSessionResolver, TheHookGivesTheFamilyOfTheContextsExit\)/);
  // The candidate runs every suite of tools/gtest-suites.json, which the series' `check` holds to every suite the source defines.
});
