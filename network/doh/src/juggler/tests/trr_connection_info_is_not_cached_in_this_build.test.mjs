// network.trr.async_connInfo is @IS_NIGHTLY_BUILD@ in StaticPrefList.yaml:
// ON in a nightly (milestone with "a1"), OFF in a release. When it is ON, TRR
// takes the connection info it cached from ONE proxy lookup (default context,
// made when the first DNS request arrives) and skips the proxy lookup of the
// request: a proxy set later by Juggler (no notification reaches the proxy
// service: only registerChannelFilter notifies, once at startup) would be
// ignored, and the connection would stay DIRECT. Our build is a release
// (milestone 162.0.2, no --as-milestone), so the pref is OFF and every DoH request
// asks the proxy filter itself. This test fails if the build ever becomes a
// nightly, or the pref stops following the milestone.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8');

test('the pref follows the milestone, as Mozilla wrote it', () => {
  assert.match(read('modules/libpref/init/StaticPrefList.yaml'),
      /- name: network\.trr\.async_connInfo\n  type: RelaxedAtomicBool\n  value: @IS_NIGHTLY_BUILD@\n/);
  assert.match(read('modules/libpref/init/StaticPrefList.yaml'),
      /#ifdef NIGHTLY_BUILD\n#define IS_NIGHTLY_BUILD      true\n/);
  const configure = read('build/moz.configure/init.configure');
  assert.match(configure, /\n    if "a1" in milestone:\n        is_nightly = True\n/);
  assert.match(configure, /\nset_define\("NIGHTLY_BUILD", milestone\.is_nightly\)\n/);
});

test('the milestone of this build is a release', () => {
  const lines = read('config/milestone.txt').split(/\r?\n/).filter(l => l && !l.startsWith('#'));
  assert.equal(lines.at(-1), '162.0.2');
  assert.doesNotMatch(lines.at(-1), /a1/);
  assert.doesNotMatch(read('.mozconfig'), /as-milestone/);
});

test('the cached connection info is used only behind that pref, and not for another context', () => {
  const text = read('netwerk/dns/TRR.cpp');
  // One Mozilla line is rewritten (registered): the pref is Mozilla's, handed to our function, which adds the lookup's
  // own context after it.
  assert.match(text, /  if \(UseDefaultServer\(\) && !useOHTTP &&\n      StealthTRRConnInfoUsable\(mOriginSuffix, StaticPrefs::network_trr_async_connInfo\(\)\)\) \{  \/\/ STEALTH-HOOK\(network\/doh\)/);
  assert.match(read('netwerk/dns/StealthTRRRequest.cpp'), /return aPrefValue && StealthTRRContextOfSuffix\(aOriginSuffix\)\.isNothing\(\);/);
  // The only reader of the cached info that opens a connection (the preconnect)
  // is on application-foreground and geckoview-initial-foreground, which desktop never fires.
  assert.match(read('modules/libpref/init/StaticPrefList.yaml'),
      /\(application-foreground, geckoview-initial-foreground\), so the\n# connection is ready before the first DNS query arrives\. Effective on Android;\n# neither topic is fired on desktop\.\n- name: network\.trr\.preconnect_on_foreground\n/);
  const service = read('netwerk/dns/TRRService.cpp');
  assert.match(service, /\} else if \(!strcmp\(aTopic, "application-foreground"\) \|\|\s+!strcmp\(aTopic, "geckoview-initial-foreground"\)\) \{\s+MaybeSpeculativeConnectToTRR\(\);/);
  // Its definition, the call of those topics, and the call that finishes one of them once the info is built.
  assert.equal(service.match(/MaybeSpeculativeConnectToTRR\(\)/g).length, 3);
  assert.match(service, /if \(aConnInfo && mPreconnectPending\.exchange\(false\)\) \{\s+MaybeSpeculativeConnectToTRR\(\);/);
});
