// What the tests that COUNT the work of NetworkObserver.js per request share: the world of _engine.mjs (the real NetworkObserver.js,
// PageNetwork and NetworkRequest on the fakes of the engine), a page, and a channel whose reads are counted.

import { buildWorld } from './_engine.mjs';

export function startWorld() {
  const world = buildWorld();
  const { engine, registry, PageNetwork } = world;
  const targets = [];

  const settle = async (rounds = 20) => {
    for (let i = 0; i < rounds; i++)
      await new Promise(resolve => setTimeout(resolve, 0));
  };

  // A page of its own (a browser context of its own): `events` is what its network says to the client, as [name, payload].
  async function newPage(label) {
    const context = registry.createBrowserContext(false);
    const window = await engine.openWindow();
    const tab = window.gBrowser.openTab(context.userContextId, browser => {
      const content = engine.newContent(browser.browsingContext, label);
      registry.onActorCreated(content.actor, browser.browsingContext.browserId, browser.browsingContext.id);
    });
    const browsingContext = tab.linkedBrowser.browsingContext;
    const target = registry.targetForBrowserId(browsingContext.browserId);
    if (!target)
      throw new Error(`no PageTarget for browser ${browsingContext.browserId} after TabOpen`);
    targets.push(target);
    await settle(5);
    const pageNetwork = PageNetwork.forPageTarget(target);
    const events = [];
    for (const name of Object.values(PageNetwork.Events))
      pageNetwork.on(name, (event, payload) => events.push([event, payload]));
    return { context, browsingContext, target, pageNetwork, events };
  }

  async function closeAll() {
    for (const target of targets) {
      try { target.close(); } catch (e) { /* closed already */ }
    }
    await settle();
    await world.io.whenIdle();
  }

  return { world, newPage, closeAll, settle };
}

// How often the product reads the load info of `channel`, its `originAttributes` and its `channelId`, from now on.
// `fields` are what the load info says (the content policy types it carries).
export function countReads(channel, fields = {}) {
  const reads = { loadInfo: 0, originAttributes: 0, channelId: 0 };
  const loadInfo = channel.loadInfo;
  Object.assign(loadInfo, fields);
  const attributes = loadInfo.originAttributes;
  const id = channel.channelId;
  Object.defineProperty(loadInfo, 'originAttributes', { get() { reads.originAttributes++; return attributes; } });
  Object.defineProperty(channel, 'loadInfo', { get() { reads.loadInfo++; return loadInfo; } });
  Object.defineProperty(channel, 'channelId', { get() { reads.channelId++; return id; } });
  return reads;
}

// The events of one kind of a page.
export const eventsOf = (page, name) => page.events.filter(([event]) => event === name).map(([, payload]) => payload);
