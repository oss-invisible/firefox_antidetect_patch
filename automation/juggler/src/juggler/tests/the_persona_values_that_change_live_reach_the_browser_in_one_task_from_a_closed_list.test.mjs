// Browser.applyPersonaLive: the values of the persona that change while the browser runs (the time zone, the language of the
// pages, the language of Firefox) arrive in ONE task, from a CLOSED list of prefs, all or nothing.
//
// The core changes the persona file of a running browser and sends this message; nothing else may change a pref at run time.
// Every `zoom.stealth.*` pref is `mirror: always`, so a constant of the persona written live would be read by a page at once:
// a name out of the list is refused and NOTHING is written. The real TargetRegistry and BrowserContext (their setters of the
// time zone and of the language), the real PersonaLive.js and the real BrowserHandler.js run here on stubs.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const exists = rel => fs.existsSync(path.join(ROOT, rel));
const read = rel => fs.readFileSync(path.join(ROOT, rel), 'utf8');

// A name the file does not define is undefined, so a test that needs it fails on its own assertion, not on a ReferenceError.
function load(file, scope, names) {
  const source = read(file).replace(/^export /gm, '');
  vm.createContext(scope);
  vm.runInContext(source + `\n;globalThis.__names = { ${names.map(n => `${n}: typeof ${n} === 'undefined' ? undefined : ${n}`).join(', ')} };`, scope);
  return scope.__names;
}

const Cr = { NS_BINDING_ABORTED: 0x804b0002, NS_ERROR_FAILURE: 0x80004005 };
const Ci = { nsIProtocolProxyChannelFilter: {} };

class EventEmitter {
  on() {}
  off() {}
  once() {}
  emit() {}
}

const { Helper } = load('Helper.js', {
  Cc: { '@mozilla.org/uuid-generator;1': { getService: () => ({}) } },
  Services: { obs: { addObserver() {}, removeObserver() {} } },
  Ci, Cr,
  ChromeUtils: { importESModule: () => ({ EventEmitter }) },
}, ['Helper']);

// The user values of a pref branch, and the order of the writes (`fail` names a pref whose write throws).
function fakePrefs(initial = {}) {
  const user = new Map(Object.entries(initial));
  const log = [];
  const state = { fail: null };
  const need = name => {
    if (!user.has(name))
      throw new Error('NS_ERROR_UNEXPECTED ' + name);
    return user.get(name);
  };
  return {
    user, log, state,
    prefHasUserValue: name => user.has(name),
    // Like Services.prefs: the fallback answers when nothing has a value.
    getStringPref: (name, fallback) => user.has(name) || fallback === undefined ? need(name) : fallback,
    setStringPref: (name, v) => {
      if (state.fail === name)
        throw new Error('NS_ERROR_FAILURE ' + name);
      log.push(['set', name, v]);
      user.set(name, v);
    },
    clearUserPref: name => { log.push(['clear', name]); user.delete(name); },
    // writeContainerTimezones (TargetRegistry.js) writes the zones of the contexts as a default value.
    getDefaultBranch: () => ({ setStringPref() {} }),
  };
}

const START = {
  'juggler.timezone.override': 'Europe/Rome',
  'juggler.locale.override': 'it-IT, it, en-US, en',
  'intl.locale.requested': 'it-IT',
  'intl.accept_languages': 'it-IT, it, en-US, en',
};

// What the session holds: the registry with two contexts, the prefs, and the handler that receives the message. The context
// setters are the product's, so the order of the effects (a field of a context, a pref) is the one the log keeps.
function session(initial = START) {
  const prefs = fakePrefs(initial);
  const fieldLog = [];
  const { TargetRegistry, BrowserContext, ianaZone } = load('TargetRegistry.js', {
    Ci, Cc: {}, Components: { results: Cr },
    ChromeUtils: { importESModule: () => ({ Helper, GoneContexts: class {}, ContextualIdentityService: {
      create: () => ({ userContextId: 10 + registry._browserContextIdToBrowserContext.size }),
      remove() {}, getPublicIdentities: () => [],
    } }), getAllDOMProcesses: () => [] },
    Services: { prefs, obs: { notifyObservers() {} } },
    NetUtil: {}, dump: () => {}, setTimeout, Date, Intl,
  }, ['TargetRegistry', 'BrowserContext', 'ianaZone']);
  const registry = Object.create(TargetRegistry.prototype);
  registry._browserContextIdToBrowserContext = new Map();
  registry._userContextIdToBrowserContext = new Map();
  const newContext = id => {
    const context = new BrowserContext(registry, id, false);
    // The pages of the context are what the setters update: one fake page per context, and the log of what it was told.
    context.pages = new Set([{
      updateLanguageOverride: () => fieldLog.push(['language', id, context.languageOverride]),
      updateTimezoneOverride: () => fieldLog.push(['timezone', id, context.timezoneOverride]),
    }]);
    return context;
  };
  const first = newContext('ctx-1');
  const second = newContext('ctx-2');

  const personaLive = exists('PersonaLive.js')
    ? load('PersonaLive.js', {}, ['applyPersonaLive', 'LIVE_PREFS'])
    : { applyPersonaLive: undefined, LIVE_PREFS: undefined };
  const modules = {
    TargetRegistry, ianaZone, applyPersonaLive: personaLive.applyPersonaLive, Helper,
    AddonManager: {}, XPIProvider: {}, PageHandler: class {}, AppConstants: {},
    stealthBeforeFirstWindow() {}, stealthAfterWindow() {},
  };
  const { BrowserHandler } = load('protocol/BrowserHandler.js', {
    ChromeUtils: { importESModule: () => modules }, Services: { prefs }, dump: () => {},
  }, ['BrowserHandler']);
  const handler = Object.create(BrowserHandler.prototype);
  handler._targetRegistry = registry;
  const send = params => handler['Browser.applyPersonaLive'](params);
  return { prefs, fieldLog, first, second, send, handler, LIVE_PREFS: personaLive.LIVE_PREFS };
}

const NEW = {
  'juggler.timezone.override': 'Asia/Tokyo',
  'juggler.locale.override': 'ja-JP, ja, en-US, en',
  'intl.locale.requested': 'ja-JP',
  'intl.accept_languages': 'ja-JP, ja, en-US, en',
};

test('the message exists in the protocol and in the handler, and a page has no way to reach it', () => {
  assert.match(read('protocol/Protocol.js'), /'applyPersonaLive': \{/, 'declared in the protocol');
  const { handler } = session();
  assert.equal(typeof handler['Browser.applyPersonaLive'], 'function', 'the handler has the message');
  // The message lives in the parent's files: no file a page's process loads names it.
  for (const file of fs.readdirSync(path.join(ROOT, 'content'))) {
    if (file.endsWith('.js') || file.endsWith('.mjs') || file.endsWith('.jsm'))
      assert.doesNotMatch(read(path.join('content', file)), /applyPersonaLive|PersonaLive/, file);
  }
  assert.match(read('moz.build'), /"PersonaLive\.js"/, 'the module is shipped');
});

test('the time zone and the languages of the contexts and the four prefs change in one call', async () => {
  const { prefs, first, second, send } = session();
  await send({
    contexts: [{ browserContextId: 'ctx-1', timezoneId: 'Asia/Tokyo', locale: NEW['intl.accept_languages'] }, { browserContextId: 'ctx-2', timezoneId: 'America/Phoenix' }],
    prefs: NEW,
  });
  assert.equal(first.timezoneOverride, 'Asia/Tokyo');
  assert.equal(first.languageOverride, 'ja-JP, ja, en-US, en');
  assert.equal(second.timezoneOverride, 'America/Phoenix');
  assert.equal(second.languageOverride, undefined, 'a context that asked for no language keeps its own state');
  for (const [name, value] of Object.entries(NEW))
    assert.equal(prefs.user.get(name), value, name);
});

test('the fields of the contexts come before the prefs, and the pref that raises languagechange is the last write', async () => {
  const { prefs, fieldLog, send } = session();
  const order = [];
  const real = prefs.setStringPref;
  prefs.setStringPref = (name, v) => { order.push(['pref', name]); real(name, v); };
  // A field written after a pref is seen as a log entry after it: share one clock.
  const pages = fieldLog;
  const push = pages.push.bind(pages);
  pages.push = entry => { order.push(['field', entry[0]]); return push(entry); };
  await send({ contexts: [{ browserContextId: 'ctx-1', timezoneId: 'Asia/Tokyo', locale: NEW['intl.accept_languages'] }], prefs: NEW });
  assert.deepEqual(order.map(([kind, name]) => `${kind}:${name}`), [
    'field:timezone', 'field:language',
    'pref:juggler.timezone.override', 'pref:juggler.locale.override', 'pref:intl.locale.requested', 'pref:intl.accept_languages',
  ]);
});

test('a name out of the closed list is refused and nothing is written, not even the names of the list that came with it', async () => {
  for (const name of ['zoom.stealth.screen.width', 'zoom.stealth.hw_concurrency', 'network.proxy.type', 'stealthfox.timezone.containers', 'general.useragent.override']) {
    const { prefs, first, fieldLog, send } = session();
    await assert.rejects(send({
      contexts: [{ browserContextId: 'ctx-1', timezoneId: 'Asia/Tokyo' }],
      prefs: { 'intl.accept_languages': NEW['intl.accept_languages'], [name]: 1920 },
    }), error => {
      assert.match(error.message, /^Browser\.applyPersonaLive: /);
      assert.ok(error.message.includes(`'${name}'`), error.message);
      return true;
    }, name);
    assert.deepEqual(prefs.log, [], `${name}: no write`);
    assert.deepEqual([...prefs.user], Object.entries(START), `${name}: the prefs are as they were`);
    assert.equal(first.timezoneOverride, undefined, `${name}: the zone of the context is as it was`);
    assert.deepEqual(fieldLog, [], `${name}: no page was told anything`);
  }
});

test('the list is exactly the four names that are consumed live, in the order they are written', () => {
  const { LIVE_PREFS } = session();
  assert.deepEqual(Array.from(LIVE_PREFS || [], ([name]) => name),
      ['juggler.timezone.override', 'juggler.locale.override', 'intl.locale.requested', 'intl.accept_languages']);
});

test('what cannot be applied is refused before anything is written', async () => {
  const cases = [
    ['a zone the engine does not open (pref)', { contexts: [], prefs: { 'juggler.timezone.override': 'Mars/Olympus' } }],
    ['a zone the engine does not open (context)', { contexts: [{ browserContextId: 'ctx-1', timezoneId: 'Mars/Olympus' }], prefs: { 'intl.accept_languages': 'de-DE, de' } }],
    ['an offset is not a zone ICU opens', { contexts: [{ browserContextId: 'ctx-1', timezoneId: '+05:00' }], prefs: {} }],
    ['a context that does not exist', { contexts: [{ browserContextId: 'ctx-9', locale: 'de-DE, de' }], prefs: { 'intl.accept_languages': 'de-DE, de' } }],
    ['a context named twice', { contexts: [{ browserContextId: 'ctx-1', locale: 'de-DE, de' }, { browserContextId: 'ctx-1', locale: 'fr-FR, fr' }], prefs: {} }],
    ['an empty value does not clear a pref', { contexts: [], prefs: { 'intl.accept_languages': '' } }],
    ['a value that is not a string', { contexts: [], prefs: { 'intl.locale.requested': 7 } }],
    ['an empty locale of a context', { contexts: [{ browserContextId: 'ctx-1', locale: '' }], prefs: {} }],
    ['a key a context does not have', { contexts: [{ browserContextId: 'ctx-1', geolocation: {} }], prefs: {} }],
    ['prefs that is not an object', { contexts: [], prefs: ['intl.accept_languages'] }],
  ];
  for (const [what, params] of cases) {
    const { prefs, first, send, fieldLog } = session();
    await assert.rejects(send(params), /^Error: Browser\.applyPersonaLive: /, what);
    assert.deepEqual(prefs.log, [], `${what}: no write`);
    assert.equal(first.timezoneOverride, undefined, `${what}: no field`);
    assert.equal(first.languageOverride, undefined, `${what}: no field`);
    assert.deepEqual(fieldLog, [], `${what}: no page was told`);
  }
});

test('the zone is written as ICU spells it, which is what the field of a context holds', async () => {
  const { prefs, first, send } = session();
  await send({ contexts: [{ browserContextId: 'ctx-1', timezoneId: 'america/phoenix' }], prefs: { 'juggler.timezone.override': 'asia/tokyo' } });
  assert.equal(prefs.user.get('juggler.timezone.override'), 'Asia/Tokyo');
  assert.equal(first.timezoneOverride, 'America/Phoenix');
});

test('a pref that already holds the value is not written again: no pref callback, no languagechange', async () => {
  const { prefs, send } = session();
  await send({ contexts: [], prefs: { ...START, 'intl.locale.requested': 'ja-JP' } });
  assert.deepEqual(prefs.log, [['set', 'intl.locale.requested', 'ja-JP']]);
});

test('a write that fails puts the prefs back in the opposite order and then the fields of the contexts', async () => {
  const { prefs, first, second, send, fieldLog } = session();
  // The context had a language and a zone of its own before the message.
  first.setLanguageOverride('de-DE, de, en-US, en');
  first.setTimezoneOverride('Europe/Berlin');
  fieldLog.length = 0;
  prefs.state.fail = 'intl.accept_languages';
  await assert.rejects(send({
    contexts: [{ browserContextId: 'ctx-1', timezoneId: 'Asia/Tokyo', locale: NEW['intl.accept_languages'] }, { browserContextId: 'ctx-2', timezoneId: 'America/Phoenix' }],
    prefs: NEW,
  }), /NS_ERROR_FAILURE intl\.accept_languages/);
  prefs.state.fail = null;
  assert.deepEqual([...prefs.user], Object.entries(START), 'the four prefs are the user values they were');
  assert.equal(first.languageOverride, 'de-DE, de, en-US, en');
  assert.equal(first.timezoneOverride, 'Europe/Berlin');
  // The second had no zone of its own: it is back on the session's, which the prefs are again.
  assert.notEqual(second.timezoneOverride, 'America/Phoenix');
  const undone = prefs.log.filter(entry => entry[0] === 'set').slice(-3).map(entry => entry[1]);
  assert.deepEqual(undone, ['intl.locale.requested', 'juggler.locale.override', 'juggler.timezone.override'].map(name => name), 'rolled back in the opposite order');
});

test('a pref that had no user value goes back to having none', async () => {
  const { prefs, send } = session({ 'juggler.timezone.override': 'Europe/Rome' });
  prefs.state.fail = 'intl.accept_languages';
  await assert.rejects(send({ contexts: [], prefs: NEW }), /NS_ERROR_FAILURE/);
  assert.deepEqual([...prefs.user], [['juggler.timezone.override', 'Europe/Rome']]);
});
