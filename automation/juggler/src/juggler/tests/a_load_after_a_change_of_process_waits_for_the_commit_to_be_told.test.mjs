// A load of the client that waits for a change of process starts after the client was told the end of the navigation
// that changed it.
//
// The change is over in the parent (DidChangeBrowserRemoteness and one task) before the parent has heard of the document
// of the new process: a goto held by the change was said started to the client before the commit that had moved the page,
// which the client then took for the end of its own navigation.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { makePage, turns, goto } from './_switch_gate_page.mjs';

const TOP = 'mainframe-9';
const request = (page, requestId, navigationId, url) =>
    page.handler._handleNetworkEvent('Network.requestWillBeSent', { requestId, navigationId, url }, TOP);

// The page is moving: navigation nav-1 to b.test was requested, the parent changes process, and the client says goto.
async function moving() {
  const page = makePage();
  request(page, '1', 'nav-1', 'http://b.test/moved');
  page.changeStarts(1);
  const answer = goto(page);
  await turns();
  return { page, answer };
}
const changeOver = async page => {
  page.changeEnds();
  page.runTasks();
  await turns();
};
const loads = page => page.loads.map(load => load[0]);
const committed = page => page.handler._frameNavigations.onDocumentInserted(TOP, 'http://b.test/moved', '', undefined);

test('the goto starts only after the commit of the navigation that moved the page was told', async () => {
  const { page, answer } = await moving();
  await changeOver(page);
  assert.deepEqual(loads(page), [], 'the page is in its new process and the client has not heard of the commit');
  committed(page);
  await answer;
  assert.deepEqual(loads(page), ['loadURI']);
  request(page, '2', 'nav-2', 'http://c.test/next');
  const said = page.events.filter(([name]) => name === 'Page.navigationStarted' || name === 'Page.navigationCommitted')
      .map(([name, payload]) => `${name} ${payload.navigationId}`);
  assert.deepEqual(said, ['Page.navigationStarted nav-1', 'Page.navigationCommitted nav-1', 'Page.navigationStarted nav-2']);
});

test('a commit told before the change is over: the goto still waits for the change', async () => {
  const { page, answer } = await moving();
  committed(page);
  await turns();
  assert.deepEqual(loads(page), []);
  await changeOver(page);
  await answer;
  assert.deepEqual(loads(page), ['loadURI']);
});

// Every other way the navigation ends.
for (const errorText of ['NS_ERROR_INVALID_CONTENT_ENCODING', 'NS_ERROR_NET_RESET', 'NS_BINDING_ABORTED']) {
  test(`the moved navigation ends in ${errorText}: the goto starts`, async () => {
    const { page, answer } = await moving();
    await changeOver(page);
    assert.deepEqual(loads(page), []);
    // NS_BINDING_ABORTED of a request the parent carries is ended by the end of that request, the others by the process.
    if (errorText === 'NS_BINDING_ABORTED')
      page.handler._frameNavigations.onDocumentRequestFailed(TOP, 'nav-1', errorText);
    else
      page.handler._frameNavigations.onNavigationAborted(TOP, 'nav-1', errorText);
    await answer;
    assert.deepEqual(loads(page), ['loadURI']);
  });
}

// The new document starts a navigation of its own before the parent has heard of the document, and its server is slow:
// the goto waits for the end of the navigation that moved the page, not for the newer one.
for (const [how, end] of [
  ['is told committed', committed],
  ['is told aborted', page => page.handler._frameNavigations.onDocumentRequestFailed(TOP, 'nav-1', 'NS_BINDING_ABORTED')],
]) {
  test(`a newer navigation is in flight and the moved one ${how}: the goto starts`, async () => {
    const { page, answer } = await moving();
    request(page, '9', 'nav-9', 'http://d.test/slow');
    await changeOver(page);
    assert.deepEqual(loads(page), []);
    end(page);
    await answer;
    assert.deepEqual(loads(page), ['loadURI']);
    assert.equal(page.handler._frameNavigations.pendingNavigationId(TOP), 'nav-9', 'the newer navigation has not ended');
  });
}

test('the process of the new document crashes, or the page is closed: the goto is released', async () => {
  const { page, answer } = await moving();
  await changeOver(page);
  assert.deepEqual(loads(page), []);
  page.target.switchGate.dispose();
  await answer;
  assert.deepEqual(loads(page), ['loadURI']);
});

test('a change with no navigation in flight is over when the page is in its new process', async () => {
  const page = makePage();
  page.changeStarts(1);
  const answer = goto(page);
  await turns();
  await changeOver(page);
  await answer;
  assert.deepEqual(loads(page), ['loadURI']);
});
