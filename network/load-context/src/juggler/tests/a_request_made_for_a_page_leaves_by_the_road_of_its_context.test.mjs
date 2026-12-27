// A request the browser makes for a page leaves as a request of that page's context: by its road, with its
// user agent.
//
// The files of the tree that make the request run as they are, with the modules of the tree they import. The
// road is the one the real TargetRegistry gives the channel, and the user agent a context declares is written
// by the real BrowserContext. The engine side is a stand-in (session(), and imageRequest below).
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { load as loadJuggler } from './_engine.mjs';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8').replaceAll('\r\n', '\n');

// A file of the tree as it is: the modules of the tree it imports are loaded, the caller gives the rest.
async function inTheTree(rel, given, name) {
  const source = read(rel);
  const imported = {};
  for (const [, url] of source.matchAll(/^import\s*\{[^}]*\}\s*from\s*"([^"]+)";/gm)) {
    const file = url.replace('moz-src:///', '')
      .replace('chrome://browser/content/genai/content/', 'browser/components/genai/content/');
    if (file !== url)
      Object.assign(imported, await import(pathToFileURL(path.join(TREE, file)).href));
  }
  const body = source.replace(/^import\s*\{[^}]*\}\s*from\s*"[^"]+";.*\n/gm, '').replace(/^export /gm, '');
  const scope = { ...given, ...imported };
  return new Function(...Object.keys(scope), `${body}\nreturn ${name};`)(...Object.values(scope));
}

const PREF = 'stealthfox.requests.containers';

// A browser with the proxy of its launch and two contexts, each with a proxy and a user agent of its own.
function session() {
  const written = new Map();
  let next = 7;
  const modules = {
    Helper: class {},
    ContextualIdentityService: { create: () => ({ userContextId: next++ }), getPublicIdentities: () => [] },
    GoneContexts: loadJuggler('GoneContexts.js', {}, ['GoneContexts']).GoneContexts,
    proxyForHost: record => record,
  };
  const { TargetRegistry, BrowserContext } = loadJuggler('TargetRegistry.js', {
    ChromeUtils: { importESModule: () => modules },
    Services: {
      prefs: {
        getStringPref: (name, fallback) => written.has(name) ? written.get(name) : fallback,
        getDefaultBranch: () => ({ setStringPref: (name, value) => written.set(name, value) }),
      },
      obs: { addObserver() {}, removeObserver() {} },
      ppmm: { sharedData: { has: () => false, set() {}, delete() {}, flush() {} } },
    },
    Ci: {}, Cc: {}, Components: { results: {}, utils: {} }, dump: () => {},
  }, ['TargetRegistry', 'BrowserContext']);
  const registry = Object.create(TargetRegistry.prototype);
  registry._browserProxy = { host: 'launch.proxy.test' };
  registry._browserContextIdToBrowserContext = new Map();
  registry._userContextIdToBrowserContext = new Map();
  const contexts = ['a', 'b'].map(name => {
    const context = new BrowserContext(registry, name, false);
    context._proxy = { host: `${name}.proxy.test` };
    context.setDefaultUserAgent(`user agent of ${name}`);
    return { name, userContextId: context.userContextId };
  });

  // What a request of the browser leaves with, from the origin attributes it was given, if any. A channel given
  // none is of the default context. A channel given those of a context also takes the user agent that context
  // declares in the pref (netwerk/protocol/http/StealthContextRequest.h, StealthGiveTheRequestItsContext).
  const leaves = attributes => {
    const userContextId = attributes?.userContextId ?? 0;
    const start = `${userContextId} User-Agent: `;
    const line = attributes && written.get(PREF)?.split('\n').find(entry => entry.startsWith(start));
    const channel = { URI: { host: 'target.test' }, loadInfo: { originAttributes: { userContextId } } };
    return {
      context: userContextId,
      road: registry.getProxyInfo(channel).host,
      userAgent: line ? line.slice(start.length) : 'user agent of Firefox',
    };
  };
  const asAPageOf = ({ name, userContextId }) =>
    ({ context: userContextId, road: `${name}.proxy.test`, userAgent: `user agent of ${name}` });
  return { contexts, leaves, asAPageOf };
}

test('the related origins of a WebAuthn check are asked for with the context, road and user agent of the page', async () => {
  const { contexts, leaves, asAPageOf } = session();
  const left = [];
  // The XMLHttpRequest of the engine: setOriginAttributes gives its channel a context.
  class Request {
    constructor() { this.listeners = {}; this.channel = {}; }
    open() {}
    setRequestHeader() {}
    setOriginAttributes(attributes) { this.attributes = attributes; }
    addEventListener(type, listener) { this.listeners[type] = listener; }
    getResponseHeader() { return 'application/json'; }
    abort() {}
    send() {
      left.push(leaves(this.attributes));
      this.status = 200;
      this.responseText = JSON.stringify({ origins: ['https://page.a.test'] });
      queueMicrotask(() => this.listeners.load());
    }
  }
  const Fetcher = await inTheTree('dom/webauthn/WebAuthnRelatedOriginFetcher.sys.mjs', {
    XMLHttpRequest: Request,
    AppConstants: { platform: 'win' },
    ChromeUtils: { defineESModuleGetters() {}, generateQI: () => () => {} },
    Services: { eTLD: { getBaseDomainFromHost: host => host } },
    Ci: {}, Cr: {}, Components: {},
  }, 'WebAuthnRelatedOriginFetcher');

  for (const { userContextId } of contexts) {
    const manager = {
      documentPrincipal: { originNoSuffix: 'https://page.a.test', host: 'page.a.test', originAttributes: { userContextId } },
    };
    await new Promise(done => new Fetcher().checkRelatedOriginRequest(
      manager, 'rp.b.test', false, false, { resolved: done, rejected: done, userCancel: done }));
  }
  assert.deepEqual(left, contexts.map(asAPageOf),
    'a request made for a page leaves with the context, the road and the user agent of that page');
});

test('the image of a link preview card is asked for with the context, road and user agent of the page', async () => {
  const { contexts, leaves, asAPageOf } = session();
  // The engine's side of a moz-remote-image URL: the request is made with the principal of its `principal`
  // parameter, the system one when there is none (image/remote/RemoteImageProtocolHandler.cpp). A null
  // principal with origin attributes gives the request that context (dom/ipc/StealthFetchDecodedImage.h).
  const imageRequest = url => {
    const principal = new URL(url).searchParams.get('principal');
    return leaves(principal === null ? undefined : JSON.parse(principal).attributes);
  };

  const lazyModules = {};
  globalThis.ChromeUtils = {
    defineESModuleGetters: (target, modules) => {
      for (const name of Object.keys(modules))
        target[name] = lazyModules[name];
    },
    defineLazyGetter: (target, name, get) => Object.defineProperty(target, name, { get }),
    importESModule() {},
    originAttributesToSuffix: attributes => `^userContextId=${attributes.userContextId}`,
  };
  globalThis.Services = {
    scriptSecurityManager: {
      createNullPrincipal: attributes => ({ attributes }),
      principalToJSON: principal => JSON.stringify(principal),
    },
    prefs: { setStringPref() {} },
    intl: {
      NumberFormat: class {
        format(n) { return String(n); }
        formatRange(from, to) { return `${from}-${to}`; }
      },
      PluralRules: class {},
    },
  };
  const { ChromeUtils, Services } = globalThis;
  lazyModules.FaviconUtils = await inTheTree('toolkit/modules/FaviconUtils.sys.mjs', {}, 'FaviconUtils');

  const html = (strings, ...values) => ({ strings, values });
  const Card = await inTheTree('browser/components/genai/content/link-preview-card.mjs', {
    ChromeUtils, Services, html, ref: () => {}, createRef: () => ({}), MozLitElement: class {},
    window: { MozXULElement: { insertFTLIfNeeded() {} }, matchMedia: () => ({ matches: false }) },
    customElements: { define() {} },
  }, 'LinkPreviewCard');
  const preview = await inTheTree('browser/components/genai/LinkPreview.sys.mjs', {
    ChromeUtils, Services, AIFeature: {}, Cc: {}, Ci: {},
    XPCOMUtils: {
      defineLazyPreferenceGetter: (target, name, pref, fallback, onUpdate, transform) =>
        Object.defineProperty(target, name, { get: () => transform ? transform(fallback) : fallback }),
    },
    Glean: { genaiLinkpreview: { start: { record() {} }, fetch: { record() {} } } },
  }, 'LinkPreview');

  // The src of the image in what the card renders.
  const imageOf = template => {
    for (const [i, value] of (template?.values ?? []).entries()) {
      const found = template.strings[i].endsWith('class="og-card-img" src=') ? value : imageOf(value);
      if (found !== undefined)
        return found;
    }
    return undefined;
  };

  const left = [];
  for (const { userContextId } of contexts) {
    let pageData;
    preview.initOrResetPreviewPanel = () => ({ append() {}, style: { setProperty() {} }, openPopupNearMouse() {} });
    preview.createOGCard = (doc, data) => {
      pageData = data;
      return { addEventListener() {} };
    };
    await preview.renderLinkPreviewPanel({
      document: { getElementById: () => null },
      gBrowser: { selectedBrowser: { browsingContext: { originAttributes: { userContextId } } } },
      browsingContext: { currentWindowGlobal: { getActor: () => ({
        fetchPageData: async url => ({
          url,
          meta: { title: 'title', description: 'description', imageUrl: 'https://page.a.test/og.png' },
          article: {},
        }),
      }) } },
    }, 'https://page.a.test/');
    const image = imageOf(Card.prototype.render.call({ pageData, renderKeyPointsSection: () => '' }));
    assert.ok(image.startsWith('moz-remote-image://?'), image);
    left.push(imageRequest(image));
  }
  assert.deepEqual(left, contexts.map(asAPageOf),
    'a request made for a page leaves with the context, the road and the user agent of that page');
});
