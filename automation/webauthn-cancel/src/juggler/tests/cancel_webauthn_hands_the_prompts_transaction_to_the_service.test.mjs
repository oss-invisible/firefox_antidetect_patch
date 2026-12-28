// Page.cancelWebAuthnRequest hands the transaction the security-key prompt is shown for to nsIWebAuthnService.cancel, the
// call the prompt's Cancel button makes (toolkit/modules/WebAuthnPromptHelper.sys.mjs, buildCancelAction), and does nothing
// when the tab has no such request.
//
// The product files are loaded unchanged (vm, `export ` removed): protocol/PageHandler.js, protocol/Protocol.js,
// protocol/PrimitiveTypes.js and StealthCancelWebAuthn.js. The engine is a fake that answers as its two components do:
// @mozilla.org/juggler/webauthn-pending;1 gives the transaction id of the tab's modal WebAuthn request or 0
// (juggler/webauthncancel/StealthWebAuthnPending.cpp), and @mozilla.org/webauthn/service;1 records each cancel(tid). What the
// page reads after the cancel is read in a real browser by the wrapper's
// tests/test_a_webauthn_request_the_client_cancels_is_rejected_as_by_cancel_e2e.py.
//
// Run: node --test juggler/tests/cancel_webauthn_hands_the_prompts_transaction_to_the_service.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');

function load(file, scope, names) {
  const source = fs.readFileSync(path.join(ROOT, file), 'utf8').replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.join(', ')} };`, scope, { filename: file });
  return scope.__names;
}

const anything = () => new Proxy({}, { get: () => class {} });
const MODULE = 'resource://gre/modules/juggler/StealthCancelWebAuthn.js';

const { t, checkScheme } = load('protocol/PrimitiveTypes.js', {}, ['t', 'checkScheme']);
const { protocol } = load('protocol/Protocol.js', {
  ChromeUtils: { importESModule: url => url.endsWith('PrimitiveTypes.js') ? { t } : anything() },
}, ['protocol']);

// The engine: `pending` maps a browsing context id to the transaction id its tab's modal request has (absent: 0).
function engine(pending, { registered = true } = {}) {
  const asked = [];
  const cancelled = [];
  const Ci = { nsIJugglerWebAuthnPending: Symbol('nsIJugglerWebAuthnPending'), nsIWebAuthnService: Symbol('nsIWebAuthnService') };
  const Cc = {
    '@mozilla.org/webauthn/service;1': {
      getService: iface => { assert.equal(iface, Ci.nsIWebAuthnService); return { cancel: tid => cancelled.push(tid) }; },
    },
  };
  if (registered) {
    Cc['@mozilla.org/juggler/webauthn-pending;1'] = {
      getService: iface => {
        assert.equal(iface, Ci.nsIJugglerWebAuthnPending);
        return { pendingTransactionId: id => { asked.push(id); return pending.get(id) ?? 0; } };
      },
    };
  }
  const module = load('StealthCancelWebAuthn.js', { Cc, Ci }, ['stealthWebAuthnPending', 'stealthCancelWebAuthn']);
  return { module, asked, cancelled };
}

// The real PageHandler, its two methods called on a page whose <browser> has `browsingContext`.
function handlerOn(module, browsingContext) {
  const { PageHandler } = load('protocol/PageHandler.js', {
    Components: { classes: {}, interfaces: { nsIWebNavigation: {}, nsIReferrerInfo: {} }, utils: {}, results: {}, Constructor: () => class {} },
    Services: {},
    ChromeUtils: { importESModule: url => url === MODULE ? module : anything() },
    dump: () => {},
  }, ['PageHandler']);
  const self = Object.create(PageHandler.prototype);
  self._pageTarget = { linkedBrowser: () => ({ browsingContext }) };
  // Through the scheme of the protocol, as the dispatcher checks the params it is sent and the result it sends back.
  const call = name => {
    const descriptor = protocol.domains.Page.methods[name];
    assert.ok(descriptor, `Page.${name} is in the protocol`);
    const params = {};
    const details = {};
    assert.ok(checkScheme(descriptor.params || {}, params, details), details.error);
    const result = self[`Page.${name}`](params);
    assert.ok(checkScheme(descriptor.returns, result, details), details.error);
    return { ...result };     // made in the context of the handler: a copy compares by value here
  };
  return call;
}

const TOP = { id: 7 };

test('a request the prompt is shown for: pending, and the cancel hands its transaction to the service once', () => {
  const { module, asked, cancelled } = engine(new Map([[7, 4242]]));
  const call = handlerOn(module, TOP);
  assert.deepEqual(call('webAuthnRequestPending'), { pending: true });
  assert.deepEqual(cancelled, [], 'asking whether one is pending cancels nothing');
  assert.deepEqual(call('cancelWebAuthnRequest'), { cancelled: true });
  assert.deepEqual(cancelled, [4242], 'nsIWebAuthnService.cancel with the transaction id of the request, the call of the Cancel button');
  assert.deepEqual(asked, [7, 7], 'the tab is named by the id of its browsing context');
});

test('the negative control: no such request, nothing pending, and the cancel does nothing and says so', () => {
  const { module, asked, cancelled } = engine(new Map([[8, 99]]));
  const call = handlerOn(module, TOP);
  assert.deepEqual(call('webAuthnRequestPending'), { pending: false });
  assert.deepEqual(call('cancelWebAuthnRequest'), { cancelled: false });
  assert.deepEqual(cancelled, [], 'the service is not called: the request of another tab is not this one');
  assert.deepEqual(asked, [7, 7]);
});

test('a page with no browsing context has no request, and the engine is not asked', () => {
  const { module, asked, cancelled } = engine(new Map([[7, 4242]]));
  const call = handlerOn(module, null);
  assert.deepEqual(call('webAuthnRequestPending'), { pending: false });
  assert.deepEqual(call('cancelWebAuthnRequest'), { cancelled: false });
  assert.deepEqual([asked, cancelled], [[], []]);
});

test('a build without the component fails loudly instead of answering that nothing is pending', () => {
  const { module, cancelled } = engine(new Map([[7, 4242]]), { registered: false });
  const call = handlerOn(module, TOP);
  assert.throws(() => call('webAuthnRequestPending'), /webauthn-pending;1 is not registered/);
  assert.throws(() => call('cancelWebAuthnRequest'), /webauthn-pending;1 is not registered/);
  assert.deepEqual(cancelled, []);
});

test('the scheme of the protocol takes only a boolean answer, so the checks above can fail', () => {
  const { returns: pendingReturns } = protocol.domains.Page.methods.webAuthnRequestPending;
  const { returns: cancelReturns } = protocol.domains.Page.methods.cancelWebAuthnRequest;
  assert.equal(checkScheme(pendingReturns, { pending: 1 }, {}), false);
  assert.equal(checkScheme(cancelReturns, { cancelled: 'yes' }, {}), false);
  assert.equal(checkScheme(cancelReturns, {}, {}), false);
  assert.equal(checkScheme(protocol.domains.Page.methods.cancelWebAuthnRequest.params, { tid: 4242 }, {}), false, 'the client cannot name a transaction');
});
