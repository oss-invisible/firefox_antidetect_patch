// The shadow mode of the tap (juggler/nettap/) is how the tap is compared with JavaScript: JavaScript does everything as
// without the tap, and the pipe writes in a file both what it sends and what the tap would have written. One pref turns it
// on, with the path of the file. A launch of the product never writes that pref. In the shadow mode JavaScript observes the
// whole network again, and a page reads the time it costs.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildWorld, fakeNetTap } from './_engine.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const PREF = 'juggler.nettap.shadowFile';

const networkTopics = obs => [...obs.topics]
    .filter(([topic, list]) => /^(http-on-|service-worker-synthesized)/.test(topic) && list.length)
    .map(([topic]) => topic)
    .sort();

test('with the pref the tap gets the file before JavaScript observes, and JavaScript observes and collects as without it', () => {
  let shadowFile = null;
  let observedAtStart = null;
  // A tap that registers nothing of its own: what observes the network here is NetworkObserver.
  const tap = obs => ({
    ...fakeNetTap(obs),
    start(client, contentTypeNames, tlsVersionNames, file) {
      shadowFile = file;
      observedAtStart = networkTopics(obs);
    },
  });
  const { engine, Services } = buildWorld({
    beforeJugglerStarts: (io, prefs) => prefs.user.set(PREF, '/shadow/one-launch.tsv'),
    tap,
  });
  assert.equal(shadowFile, '/shadow/one-launch.tsv');
  assert.deepEqual(observedAtStart, [], 'the observers of a topic run the last first: the tap reads what JavaScript left');
  assert.deepEqual(networkTopics(Services.obs), [
    'http-on-examine-cached-response',
    'http-on-examine-merged-response',
    'http-on-examine-response',
    'http-on-modify-request',
    'service-worker-synthesized-response',
  ]);
  assert.equal(engine.collectors.size, 1, 'the redirects are told to JavaScript');
});

function productFiles(directory) {
  return fs.readdirSync(directory, { withFileTypes: true }).flatMap(entry => {
    const file = path.join(directory, entry.name);
    if (entry.isDirectory())
      return entry.name === 'tests' ? [] : productFiles(file);
    return [file];
  });
}

test('the pref of the shadow is named in one place of the product, which reads it with no file as its default', () => {
  const places = productFiles(ROOT).flatMap(file => fs.readFileSync(file, 'utf8').split('\n')
      .filter(line => line.includes('juggler.nettap.'))
      .map(line => [path.relative(ROOT, file).split(path.sep).join('/'), line.trim()]));
  assert.deepEqual(places, [['NetworkObserver.js', `const shadowPath = Services.prefs.getStringPref('${PREF}', '');`]]);
});
