/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// A StartupCache write holds mTableLock from its first entry to its last, and
// the main thread takes the same lock in GetBuffer() for every module it
// loads. A write with lowered I/O priority (on Windows the background mode,
// which lowers the CPU priority too) can be starved for tens of seconds under
// load, and the main thread waits behind it. So the default of
// MaybeWriteOffMainThread's aUseLowPriorityIO is false, and no call asks for
// true.

import { test } from 'node:test';
import assert from 'node:assert';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = f => fs.readFileSync(path.join(ROOT, f), 'utf8');

test('a startup cache write does not lower its I/O priority unless a call asks for it', () => {
  assert.match(read('startupcache/StartupCache.h'),
    /void MaybeWriteOffMainThread\(WriteType aWriteType,\s*bool aUseLowPriorityIO = false\);  \/\/ STEALTH-HOOK\(platform\/startup-cache\)/);
});

test('no call of the startup cache write asks for the lowered priority', () => {
  const code = read('startupcache/StartupCache.cpp').replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*/g, '');
  const calls = [...code.matchAll(/(?<!::)MaybeWriteOffMainThread\(([^)]*)\)/g)].map(m => m[1].trim());
  assert.ok(calls.length >= 2, 'the calls are gone');
  for (const args of calls) {
    assert.match(args, /^WriteType::\w+(,\s*false)?$/, args);
  }
});
