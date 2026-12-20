// RULE (juggler-01): Page.navigate, the command behind `page.goto`, loads the URL as the navigation of the first page
// the retail Firefox 159 opens at start-up: without a user gesture. Its request then carries Sec-Fetch-Site: none and
// no Sec-Fetch-User (netwerk/protocol/http/SecFetch.cpp:353-373); with `hasValidUserGestureActivation: true` the
// request carried Sec-Fetch-User: ?1, which the retail sends only for a URL a person typed, and a page that reads the
// header saw a navigation no retail produces from a script.
//
// What this test does, from the tree and without a browser: it takes the real method `Page.navigate` out of
// PageHandler.js, runs it on a handler whose browsing context records the arguments of loadURI, and reads the flag.
// The other arguments are asserted too, because the decision leaves them as they are: the system principal as the
// triggering principal, LOAD_FLAGS_IS_LINK, and the referrer info of the `referer` argument.
//
// Negative control: the same method with the flag at `true` (the code before the decision) fails the assertion on the
// flag, so the test is red on the old code by assertion and not by an error.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const JUGGLER = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = fs.readFileSync(path.join(JUGGLER, 'protocol/PageHandler.js'), 'utf8');

// The text of the method `Page.navigate` of the class, comments and all, by matching its braces.
function navigateText(code) {
  const at = code.search(/^  async \['Page\.navigate'\]\(/m);
  assert.ok(at >= 0, "Page.navigate is a method of PageHandler");
  const open = code.indexOf('{', code.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < code.length; i++) {
    if (code[i] === '{') depth++;
    else if (code[i] === '}' && --depth === 0)
      return code.slice(at, i + 1);
  }
  throw new Error('unbalanced Page.navigate');
}

const SYSTEM_PRINCIPAL = { system: true };
const LOAD_FLAGS_IS_LINK = 0x4000;

// Runs Page.navigate of `code` on a handler with the browsing context stubbed; returns what loadURI received.
async function navigate(code, args) {
  const loads = [];
  const browsingContext = {
    id: 11,
    currentURI: null,
    loadURI: (uri, options) => loads.push({ uri, options }),
  };
  const scope = {
    NetUtil: { newURI: spec => ({ spec, hasRef: false }) },
    Services: {
      io: { newURI: spec => ({ spec }) },
      scriptSecurityManager: { getSystemPrincipal: () => SYSTEM_PRINCIPAL },
    },
    Ci: { nsIWebNavigation: { LOAD_FLAGS_IS_LINK }, nsIReferrerInfo: { UNSAFE_URL: 2 } },
    Components: { Constructor: () => function (policy, sendReferrer, uri) { Object.assign(this, { policy, sendReferrer, uri }); } },
    helper: {
      addObserver: () => () => {},
      toProtocolNavigationId: id => 'nav-' + id,
    },
  };
  const names = Object.keys(scope);
  const methods = new Function(...names, 'return {\n' + navigateText(code) + '\n};')(...names.map(n => scope[n]));
  const handler = Object.assign(Object.create(methods), {
    _pageTarget: { frameIdToBrowsingContext: () => browsingContext },
  });
  const result = await handler['Page.navigate'](args);
  return { loads, result };
}

test('Page.navigate loads without a user gesture, and keeps the principal, the link flag and the referrer', async () => {
  const { loads } = await navigate(source, { frameId: 'frame-1', url: 'http://site.test/a', referer: 'http://from.test/' });
  assert.equal(loads.length, 1, 'one load');
  const { uri, options } = loads[0];
  assert.equal(uri.spec, 'http://site.test/a');
  assert.equal(options.hasValidUserGestureActivation, false, 'the load carries no user gesture');
  assert.equal(options.triggeringPrincipal, SYSTEM_PRINCIPAL);
  assert.equal(options.loadFlags, LOAD_FLAGS_IS_LINK);
  assert.equal(options.referrerInfo.uri.spec, 'http://from.test/');
});

test('without a referer the load has no referrer info, and still no user gesture', async () => {
  const { loads } = await navigate(source, { frameId: 'frame-1', url: 'http://site.test/b' });
  assert.equal(loads[0].options.hasValidUserGestureActivation, false);
  assert.equal(loads[0].options.referrerInfo, null);
});

test('negative control: the method as it was, with the gesture, fails the assertion on the flag', async () => {
  const old = source.replace('hasValidUserGestureActivation: false', 'hasValidUserGestureActivation: true');
  assert.notEqual(old, source, 'the source carries the flag the control flips');
  const { loads } = await navigate(old, { frameId: 'frame-1', url: 'http://site.test/a' });
  assert.throws(() => assert.equal(loads[0].options.hasValidUserGestureActivation, false), assert.AssertionError);
});
