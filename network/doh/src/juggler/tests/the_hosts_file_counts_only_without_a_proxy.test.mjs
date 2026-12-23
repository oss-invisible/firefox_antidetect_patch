// The hosts file of the machine is read as retail Firefox reads it, and it does not count for a lookup of a road with a proxy.
//
// The source is retail Firefox 159 and 162 on a machine with no proxy (run 51216265695 of oss-invisible/playwright): a name written in
// the hosts file is connected to the address written there and nowhere else. The list of those names is also what makes the resolver
// ask no HTTPS record for them (nsHostResolver.cpp), so an engine that reads no file asks the record of such a name on the real
// network and goes where it says. So network.trr.exclude-etc-hosts keeps Mozilla's default, true. A name of a road with a proxy goes
// to the proxy whatever the hosts file says: the lookup of that road asks for TRR only (StealthSessionResolver.cpp), and for that
// request the list does not count. The decision is per lookup, so a context with a proxy beside a direct one is right for both.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8');

test("network.trr.exclude-etc-hosts keeps Mozilla's default, and nothing of ours writes it", () => {
  const text = read('modules/libpref/init/StaticPrefList.yaml');
  const start = text.indexOf('\n- name: network.trr.exclude-etc-hosts\n');
  assert.ok(start >= 0);
  const declaration = text.slice(start + 1, text.indexOf('\n\n', start + 1));
  assert.match(declaration, /^  value: true$/m);
  for (const file of ['juggler/TrrPrefs.js', 'modules/libpref/init/StealthPrefs.js', 'modules/libpref/init/StealthPrefList.yaml',
    'modules/libpref/init/all.js', 'browser/app/profile/firefox.js'])
    assert.doesNotMatch(read(file), /network\.trr\.exclude-etc-hosts/, file);
});

test('the list does not count for a lookup that asks for TRR only, and that is the lookup of a road with a proxy', () => {
  assert.match(read('netwerk/dns/TRRService.cpp'),
    /if \(StealthHostsFileCounts\(aRequestMode, mEtcHostsDomains\.Contains\(subdomain\)\)\)/);
  assert.match(read('netwerk/dns/StealthRequestTRRMode.h'),
    /StealthHostsFileCounts\(nsIRequest::TRRMode aMode, bool aListed\) \{\s*return aMode != nsIRequest::TRR_ONLY_MODE && aListed;\s*\}/);
  assert.match(read('netwerk/dns/StealthSessionResolver.cpp'),
    /aContextHasProxy\s*\?\s*nsIDNSService::GetFlagsFromTRRMode\(nsIRequest::TRR_ONLY_MODE\)\s*:\s*nsIDNSService::RESOLVE_TRR_DISABLED_MODE/);
});
