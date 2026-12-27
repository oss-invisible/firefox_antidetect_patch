// A notification bar of the browser window takes its height from the content of the tab, as in every Firefox: the page
// reads a smaller innerHeight and a lower origin, and the window keeps its size. Juggler pins the page's <browser> to
// the viewport of the session, so the pin follows the bars, whoever chose the viewport. The declared default is the
// content of a window without bars. A viewport the client chose is exact at the client's command, which sizes the
// window around the bars of that moment.
//
// What this test does, without a browser: the real TargetRegistry on the engine of _engine.mjs, one page in a window of
// its own, a notifications toolbar whose height the test changes, and a window and a <browser> that record what reaches
// them. What a page reads is the wrapper's end-to-end test.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { buildWorld } from './_engine.mjs';

const settle = async () => {
  for (let i = 0; i < 20; i++)
    await new Promise(resolve => setTimeout(resolve, 0));
};

// The ResizeObserver of a chrome window: it reports once when it starts to observe, then at each change.
function resizeObservers() {
  const live = new Set();
  class ResizeObserver {
    constructor(callback) { this.callback = callback; this.targets = new Set(); live.add(this); }
    observe(target) {
      this.targets.add(target);
      queueMicrotask(() => this.targets.has(target) && this.callback());
    }
    disconnect() { this.targets.clear(); live.delete(this); }
  }
  const on = target => [...live].filter(observer => observer.targets.has(target));
  return { ResizeObserver, report: target => on(target).forEach(o => o.callback()), count: target => on(target).length };
}

// A maximized window of 1920x1032 whose content is 1920x947 under 85 px of UI, and the bars below that UI.
async function page({ declared = true, barAtBirth = 0 } = {}) {
  const { engine, registry } = buildWorld();
  const observers = resizeObservers();
  const toolbar = { height: barAtBirth, getBoundingClientRect() { return { height: this.height }; } };
  const resizes = [];

  const context = registry.createBrowserContext(false);
  await context.setDefaultViewport({ viewportSize: { width: 1920, height: 947 }, isDeclaredDefault: declared });
  const window = await engine.openWindow();
  Object.assign(window, {
    ResizeObserver: observers.ResizeObserver,
    innerWidth: 1920,
    innerHeight: 1032,
    STATE_MAXIMIZED: 1,
    windowState: 1,
    resizeBy(x, y) { resizes.push([x, y]); this.innerWidth += x; this.innerHeight += y; },
  });
  window.document.documentElement = { getAttribute: () => null };

  const tab = window.gBrowser.openTab(context.userContextId, browser => {
    const style = {
      width: '', height: '',
      setProperty(name, value) { this[name] = value; },
      removeProperty(name) { this[name] = ''; },
    };
    const stack = {
      style: { setProperty() {}, removeProperty() {} },
      getBoundingClientRect: () => ({ y: 85 + toolbar.height }),
    };
    browser.style = style;
    browser.closest = () => stack;
    browser.getBoundingClientRect = () => ({
      width: parseFloat(style.width) || 1920,
      height: parseFloat(style.height) || 947 - toolbar.height,
    });
    browser.ownerDocument = { getElementById: id => id === 'notifications-toolbar' ? toolbar : null };
    browser.browsingContext.stealthWindowFollowsViewport = () => {};
    const content = engine.newContent(browser.browsingContext, 'page');
    registry.onActorCreated(content.actor, browser.browsingContext.browserId, browser.browsingContext.id);
  });
  await settle();

  const browser = tab.linkedBrowser;
  const target = registry._browserToTarget.get(browser);
  const bar = async height => {
    toolbar.height = height;
    observers.report(toolbar);
    await settle();
  };
  return { window, context, tab, browser, target, toolbar, resizes, bar, observers };
}

test('a bar takes its height from the pinned content, step by step, and the window keeps its size', async () => {
  const at = await page();
  assert.equal(at.browser.style.height, '947px');
  for (const height of [3, 17.5, 31, 40]) {
    await at.bar(height);
    assert.equal(at.browser.style.height, `${947 - height}px`);
  }
  await at.bar(0);
  assert.equal(at.browser.style.height, '947px');
  assert.deepEqual(at.resizes, []);
});

test('a bar already there when the page is born is taken at once', async () => {
  const at = await page({ barAtBirth: 40 });
  assert.equal(at.browser.style.height, '907px');
  assert.deepEqual(at.resizes, []);
});

test('a bar takes its height from a viewport the client chose too, and the window keeps its size', async () => {
  const at = await page({ declared: false });
  assert.equal(at.browser.style.height, '947px');
  await at.bar(40);
  assert.equal(at.browser.style.height, '907px');
  await at.bar(0);
  assert.equal(at.browser.style.height, '947px');
  assert.deepEqual(at.resizes, []);
});

test('a viewport the client sets while a bar is there is exact, and the bar that leaves gives its height back', async () => {
  const at = await page();
  await at.bar(40);
  await at.target.setViewportSize({ width: 1920, height: 947 });
  assert.equal(at.browser.style.height, '947px');
  assert.deepEqual(at.resizes, [[0, 40]]);
  await at.bar(0);
  assert.equal(at.browser.style.height, '987px');
  assert.deepEqual(at.resizes, [[0, 40]]);
});

test('the default viewport the client sends again counts the bars of that moment', async () => {
  const at = await page({ declared: false });
  await at.bar(40);
  await at.context.setDefaultViewport({ viewportSize: { width: 1920, height: 947 } });
  await settle();
  assert.equal(at.browser.style.height, '947px');
  assert.deepEqual(at.resizes, [[0, 40]]);
});

test('in fullscreen only the bar of now counts, and out of it the chosen viewport is back around its bars', async () => {
  const at = await page();
  await at.bar(40);
  await at.target.setViewportSize({ width: 1920, height: 947 });
  // The window is fullscreen and the bar is hidden: the observer of the bars can report before the window's event.
  at.window.fullScreen = true;
  await at.bar(0);
  assert.equal(at.browser.style.height, '947px');
  at.window.dispatch('fullscreen');
  await settle();
  assert.equal(at.browser.style.height, '');
  at.window.fullScreen = false;
  await at.bar(40);
  at.window.dispatch('fullscreen');
  await settle();
  assert.equal(at.browser.style.height, '947px');
  await at.bar(0);
  assert.equal(at.browser.style.height, '987px');
  assert.deepEqual(at.resizes, [[0, 40]]);
});

test('the window of a page born with a bar and a viewport the client chose holds both', async () => {
  const at = await page({ declared: false, barAtBirth: 40 });
  assert.equal(at.browser.style.height, '947px');
  assert.deepEqual(at.resizes, [[0, 40]]);
  await at.bar(0);
  assert.equal(at.browser.style.height, '987px');
  assert.deepEqual(at.resizes, [[0, 40]]);
});

test('a bar never resizes a window that is not the size of this viewport', async () => {
  // Two tabs of one window with two viewports: the window is what the last command made it.
  const at = await page({ declared: false });
  at.window.innerHeight = 800;
  await at.bar(40);
  assert.equal(at.browser.style.height, '907px');
  assert.deepEqual(at.resizes, []);
});

test('a bar that moves while the content is awaited does not resize the window', async () => {
  const at = await page();
  at.target._awaitContentSize = async () => { at.toolbar.height = 40; };
  await at.target.updateViewportSize();
  assert.deepEqual(at.resizes, []);
});

test('the wait for the content ends at a size the <browser> takes on the way', async () => {
  const at = await page();
  // The content never has the size awaited first: the bar moved before it got there.
  const never = new Promise(() => {});
  at.target._contentMux = {
    connect: () => ({ send: (name, size) => size.deviceHeight === 907 ? Promise.resolve() : never }),
  };
  let ended = false;
  at.target._awaitContentSize(1920, 947).then(() => ended = true);
  await settle();
  assert.equal(ended, false);
  at.browser.style.height = '907px';
  at.observers.report(at.browser);
  await settle();
  assert.equal(ended, true);
  assert.equal(at.observers.count(at.browser), 0);
});

test('the observer of the bars goes with the page', async () => {
  const at = await page();
  assert.equal(at.observers.count(at.toolbar), 1);
  at.window.gBrowser.removeTab(at.tab);
  await settle();
  assert.equal(at.observers.count(at.toolbar), 0);
});
