// A request the browser makes for a page carries the page's origin attributes.
//
// The image of a link preview card: our module over stand-ins for the window and for the principal
// services, and the lines of Mozilla's files that go through it.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8').replaceAll('\r\n', '\n');
const MODULE = 'browser/components/genai/content/link-preview-card-stealth.mjs';
const { StealthImageOfPage, StealthPageDataInContext } = await import(pathToFileURL(path.join(TREE, MODULE)).href);

let principals = 0;
globalThis.ChromeUtils = {
  originAttributesToSuffix: attributes => (attributes.userContextId ? `^userContextId=${attributes.userContextId}` : ''),
};
globalThis.Services = {
  scriptSecurityManager: {
    createNullPrincipal: attributes => ({ attributes, id: ++principals }),
    principalToJSON: principal => JSON.stringify(principal),
  },
};

const tab = userContextId => ({ browsingContext: { originAttributes: { userContextId } } });
const window_ = userContextId => ({ gBrowser: { selectedBrowser: tab(userContextId) } });
const attributesIn = url => JSON.parse(new URLSearchParams(url.slice(url.indexOf('?'))).get('principal')).attributes;
const IMAGE = 'moz-remote-image://?url=https%3A%2F%2Fpage.a.test%2Fog.png';

test("a request the browser makes for a page carries the page's origin attributes", async () => {
  const win = window_(7);
  const reading = StealthPageDataInContext(win, Promise.resolve({ url: 'https://page.a.test/' }));
  win.gBrowser.selectedBrowser = tab(9);   // another tab by the time the page is read
  const data = await reading;
  assert.equal(data.url, 'https://page.a.test/');
  const url = StealthImageOfPage(data, IMAGE);
  assert.ok(url.startsWith(IMAGE + '&principal='), url);
  assert.deepEqual(attributesIn(url), { userContextId: 7 });
});

test('one context keeps one URL for an image, and each context has its own', async () => {
  const data = id => StealthPageDataInContext(window_(id), Promise.resolve({}));
  const [first, again, other, none] = await Promise.all([data(3), data(3), data(4), data(0)]);
  assert.equal(StealthImageOfPage(first, IMAGE), StealthImageOfPage(again, IMAGE));
  assert.deepEqual([first, other, none].map(d => attributesIn(StealthImageOfPage(d, IMAGE))),
    [{ userContextId: 3 }, { userContextId: 4 }, { userContextId: 0 }]);
});

test('data with no page gives no image, and a page that cannot be read stays an error', async () => {
  assert.equal(StealthImageOfPage({}, IMAGE), '');
  await assert.rejects(StealthPageDataInContext(window_(1), Promise.reject(new Error('unread'))), /unread/);
});

test("Mozilla's lines go through the module", () => {
  const url = 'from "chrome://browser/content/genai/content/link-preview-card-stealth.mjs";  // STEALTH-HOOK(network/load-context)\n';
  const preview = read('browser/components/genai/LinkPreview.sys.mjs');
  assert.ok(preview.includes('import { StealthPageDataInContext } ' + url));
  assert.ok(preview.includes('const pageData = await StealthPageDataInContext(win, actor.fetchPageData(url));  // STEALTH-HOOK(network/load-context)\n'));
  const card = read('browser/components/genai/content/link-preview-card.mjs');
  assert.ok(card.includes('import { StealthImageOfPage } ' + url));
  assert.ok(card.includes('src=${StealthImageOfPage(this.pageData, ogImageUrl)} '));
  assert.ok(!card.includes('src=${ogImageUrl}'));
  const child = read('dom/ipc/ContentChild.cpp');
  assert.ok(child.includes('  image::StealthFetchDecodedImage(aURI, size, aPrincipal)  // STEALTH-HOOK(network/load-context)\n'));
  assert.ok(child.includes('#include "StealthFetchDecodedImage.h"  // STEALTH-HOOK(network/load-context)\n'));
  assert.ok(read('browser/components/genai/jar.mn').includes('(content/link-preview-card*)'));
});
