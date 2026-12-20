/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// Browser.applyPersonaLive: the five values of the persona that change while the browser runs (the time zone, the
// languages of the pages, the language of Firefox, the keyboard and the position) reach the browser in ONE task.
// The keyboard and the position never come here: the keyboard is the client's, and the position has its own command
// (Browser.setGeolocationOverride). What comes here are the time zone and the two languages.
//
// The message is internal: Playwright does not expose it, a page cannot call it, and it raises no event of its own.
// What a page can read changes the way it changes in a retail Firefox whose user changed the time zone or the
// language of the system: the context's fields (BrowserContext.setTimezoneOverride / setLanguageOverride, the same
// setters the protocol has always had) and four prefs the engine already reads at every use.
//
// THE CLOSED LIST. The prefs are the ones the engine reads when they change (the table in LIVE_PREFS). Any other
// name is refused, with nothing written: every `zoom.stealth.*` pref is `mirror: always`, so a fixed value written
// while the browser runs would be read by a page at once, and a persona value that is constant in the core must not
// become writable here. The list is also the order of the writes (see LIVE_PREFS).
//
// ALL OR NOTHING. Everything is checked before anything is written. A write that fails puts the prefs back, in the
// opposite order, and then the fields of the contexts, as syncTrrPrefs (TrrPrefs.js) does for its three prefs.

// In the order they are written. Each entry: the name, and what it must hold beyond a non-empty string.
//  - juggler.timezone.override  the session's zone (intl/locale/StealthSessionPrefs.cpp, OrSessionTimezone): the floor
//    under every context that has no zone of its own, read at each use. An IANA zone ICU opens, never anything else:
//    a zone it cannot open resolves to the MACHINE's zone (js/src/vm/DateTime.cpp), so the pref would hand the host's.
//  - juggler.locale.override    the session's Accept-Language list (OrSessionLanguage): the floor under every context
//    that has no list of its own, and the seed of every new top BrowsingContext (BrowsingContext::Attach).
//  - intl.locale.requested      the language of Firefox (LocaleService::RequestedLocalesChanged, an observer): the
//    app locales change and `intl:app-locales-changed` is told. Nothing a page reads.
//  - intl.accept_languages      LAST, because it is the one that makes the page hear `languagechange`
//    (nsGlobalWindowInner::Observe, the pref callback of the workers in RuntimeService.cpp, the header of requests
//    with no BrowsingContext in nsHttpHandler.cpp): the field of the context was written before, so a handler of
//    that event reads the new list, and the floors are already written.
export const LIVE_PREFS = [
  ['juggler.timezone.override', 'zone'],
  ['juggler.locale.override', 'list'],
  ['intl.locale.requested', 'list'],
  ['intl.accept_languages', 'list'],
];

const NAME = 'Browser.applyPersonaLive';

function refuse(message) {
  return new Error(`${NAME}: ${message}`);
}

function isText(value) {
  return typeof value === 'string' && value.trim() !== '' && !/[\u0000-\u001f\u007f]/.test(value);
}

function readUserValue(prefs, name) {
  return prefs.prefHasUserValue(name) ? prefs.getStringPref(name) : undefined;
}

// Every check, and nothing written. Returns what to write.
function plan({ registry, ianaZone, prefs: prefService }, { contexts, prefs }) {
  if (!Array.isArray(contexts))
    throw refuse('contexts must be a list');
  if (prefs === null || typeof prefs !== 'object' || Array.isArray(prefs))
    throw refuse('prefs must be an object of name and value');

  const names = new Map(LIVE_PREFS);
  const writes = [];
  for (const name of Object.keys(prefs)) {
    if (!names.has(name))
      throw refuse(`'${name}' is not one of the values that change while the browser runs; nothing was written`);
  }
  for (const [name, kind] of LIVE_PREFS) {
    if (!Object.prototype.hasOwnProperty.call(prefs, name))
      continue;
    const value = prefs[name];
    if (!isText(value))
      throw refuse(`'${name}' must be a non-empty string; nothing was written`);
    // The zone is written as ICU spells it, as BrowserContext.setTimezoneOverride stores it: Intl accepts any case
    // and ICU's own lookup, the one the engine's realms go through, is exact.
    const zone = kind === 'zone' ? ianaZone(value) : undefined;
    if (kind === 'zone' && zone === undefined)
      throw refuse(`'${value}' is not a time zone the engine opens; nothing was written`);
    writes.push([name, kind === 'zone' ? zone : value]);
  }

  const seen = new Set();
  const fields = [];
  for (const entry of contexts) {
    if (entry === null || typeof entry !== 'object')
      throw refuse('every context must be an object');
    for (const key of Object.keys(entry)) {
      if (!['browserContextId', 'timezoneId', 'locale'].includes(key))
        throw refuse(`a context has no '${key}'; nothing was written`);
    }
    const { browserContextId, timezoneId, locale } = entry;
    if (seen.has(browserContextId))
      throw refuse(`the context ${browserContextId} is named twice; nothing was written`);
    seen.add(browserContextId);
    const context = registry.browserContextForId(browserContextId);
    if (!context)
      throw refuse(`no browser context ${browserContextId}; nothing was written`);
    if (timezoneId !== undefined && (!isText(timezoneId) || ianaZone(timezoneId) === undefined))
      throw refuse(`'${timezoneId}' is not a time zone the engine opens; nothing was written`);
    if (locale !== undefined && !isText(locale))
      throw refuse(`the locale of a context must be a non-empty list of languages; nothing was written`);
    fields.push({
      context,
      timezoneId: timezoneId === undefined ? undefined : ianaZone(timezoneId),
      locale,
      was: { timezoneOverride: context.timezoneOverride, languageOverride: context.languageOverride },
    });
  }
  return { fields, writes, was: writes.map(([name]) => [name, readUserValue(prefService, name)]) };
}

// Best effort: the error that matters is the one that started the roll back.
function rollBack(prefService, written, fields) {
  for (const [name, value] of [...written].reverse()) {
    try {
      if (value === undefined) {
        if (prefService.prefHasUserValue(name))
          prefService.clearUserPref(name);
      } else if (readUserValue(prefService, name) !== value) {
        prefService.setStringPref(name, value);
      }
    } catch (e) {}
  }
  for (const { context, was, timezoneId, locale } of fields) {
    try {
      // A context that had no value of its own goes back to the session's, which the prefs above already are.
      if (locale !== undefined)
        context.setLanguageOverride(was.languageOverride);
      if (timezoneId !== undefined)
        context.setTimezoneOverride(was.timezoneOverride);
    } catch (e) {}
  }
}

/**
 * `deps`: `registry` (the TargetRegistry), `ianaZone` (TargetRegistry.js) and `prefs` (Services.prefs).
 * Throws, with nothing changed, when the message is refused; throws after putting everything back when a write fails.
 */
export function applyPersonaLive(deps, params) {
  const { fields, writes, was } = plan(deps, params);
  const prefService = deps.prefs;
  const written = [];
  const touched = [];
  try {
    // The fields first, then the prefs: a handler of `languagechange` (the pref's observer) reads the new list.
    for (const field of fields) {
      touched.push(field);
      if (field.timezoneId !== undefined)
        field.context.setTimezoneOverride(field.timezoneId);
      if (field.locale !== undefined)
        field.context.setLanguageOverride(field.locale);
    }
    for (const [name, value] of writes) {
      if (readUserValue(prefService, name) === value)
        continue;
      written.push(was.find(([known]) => known === name));
      prefService.setStringPref(name, value);
    }
  } catch (e) {
    rollBack(prefService, written, touched);
    throw e;
  }
}
