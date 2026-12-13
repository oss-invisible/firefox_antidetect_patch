// The folder of the bodies of a page (`<local profile dir>/juggler-bodies/<page id>`, PageNetwork._bodiesDirectory) was joined again at
// every request that kept a body, and once more when the page closed: a call of the engine for the profile folder and two joins each. It
// is joined once for the page, at its first body, and the same folder is the one the bodies are written in and the one removed at the end.
//
//   a  the profile folder is asked once for each page that writes bodies, however many requests and chunks come, and not again at the close
//   b  the folder of a page is the one all its bodies are in, differs from the folder of another page, and is gone with the page
//
// Run: node --test juggler/tests/*.test.mjs

import { test, after } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { startWorld } from './_per_request_work.mjs';

const { world, newPage, closeAll } = startWorld();
const { engine, Services, io, bodyTee } = world;
after(closeAll);

// The root is asked of the engine by `PathUtils.localProfileDir`: every ask is counted from here (the start of the observer, which
// cleans the root, was before it).
const profile = io.PathUtils.localProfileDir;
let profileAsks = 0;
Object.defineProperty(io.PathUtils, 'localProfileDir', { get() { profileAsks++; return profile; }, configurable: true });

// One request of the page with `chunks` chunks of body, to its end.
function request(page, name, chunks) {
  const channel = engine.newChannel({
    url: `https://site.test/${name}`,
    browsingContext: page.browsingContext,
    userContextId: page.context.userContextId,
    listener: { onStartRequest() {}, onDataAvailable() {}, onStopRequest() {} },
  });
  Services.obs.notifyObservers(channel, 'http-on-modify-request');
  engine.offerToInterceptController(channel);
  channel.listener.onStartRequest(channel);
  for (let i = 0; i < chunks; i++)
    channel.listener.onDataAvailable(channel, { data: 'abcde', length: 5 }, i * 5, 5);
  channel.listener.onStopRequest(channel, 0);
  Services.obs.notifyObservers(channel, 'http-on-stop-request');
  return String(channel.channelId);
}

const filesOf = ids => bodyTee.opened.filter(handle => ids.some(id => handle.copy.path.endsWith(path.sep + id))).map(handle => handle.copy.path);

test('a: the profile folder is asked once for each page that writes bodies, and not again when the page closes', async () => {
  const first = await newPage('first');
  const second = await newPage('second');
  profileAsks = 0;
  for (let i = 0; i < 6; i++)
    request(first, `one-${i}`, 3);
  assert.equal(profileAsks, 1, `${profileAsks} asks of the profile folder for 6 bodies of one page`);
  for (let i = 0; i < 4; i++)
    request(second, `two-${i}`, 2);
  assert.equal(profileAsks, 2, `${profileAsks} asks for 10 bodies of two pages`);
  first.target.close();
  second.target.close();
  await io.whenIdle();
  assert.equal(profileAsks, 2, `${profileAsks} asks after the two pages closed: the close joins nothing again`);
});

test('b: every body of a page is in the folder of the page, the pages have folders of their own, and the folder goes with its page', async () => {
  const first = await newPage('b-first');
  const second = await newPage('b-second');
  const firstIds = [0, 1, 2].map(i => request(first, `b1-${i}`, 2));
  const secondIds = [0, 1].map(i => request(second, `b2-${i}`, 2));
  await io.whenIdle();
  const firstFiles = filesOf(firstIds);
  const secondFiles = filesOf(secondIds);
  assert.equal(firstFiles.length, 3);
  assert.equal(secondFiles.length, 2);
  const firstFolder = path.dirname(firstFiles[0]);
  const secondFolder = path.dirname(secondFiles[0]);
  assert.ok(firstFiles.every(file => path.dirname(file) === firstFolder));
  assert.ok(secondFiles.every(file => path.dirname(file) === secondFolder));
  assert.notEqual(firstFolder, secondFolder);
  assert.equal(firstFolder, path.join(profile, 'juggler-bodies', first.target.id()));
  assert.equal(secondFolder, path.join(profile, 'juggler-bodies', second.target.id()));
  assert.ok(fs.existsSync(firstFolder), 'the folder is on the disk while the page lives');

  first.target.close();
  await io.whenIdle();
  assert.ok(!fs.existsSync(firstFolder), 'the folder of the page that closed is removed');
  assert.ok(fs.existsSync(secondFolder), 'the folder of the page that is open stays');
});
