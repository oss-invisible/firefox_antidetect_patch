// RULE: the menus of the browser chrome (context menu, autocomplete list, select dropdown) are closed by the PRESS of a
// button and by the wheel, as the platform's own rollup does, and never by the release of a button or by a move.
//
// Windows rolls popups up on WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN and the wheel (nsWindow::DealWithPopups);
// GTK in OnButtonPressEvent and OnScrollEvent (nsWindow::CheckForRollup). Neither reaches for the release. A Juggler
// click is a press then a release; the parent opens the select dropdown for the press (Forms:ShowDropDown), and a
// release that closed menus first closed the popup the click had just opened.
//
// What this test reads, from the tree and without a browser: the call of `ensureContextMenuClosed` in
// `_dispatchMouseEvent` has a guard, the guard is true for 'mousedown' and false for 'mouseup' and 'mousemove', the
// call is the only one in that method, and the wheel handler still calls it unguarded.
//
// Negative control: the handler as it was (the call before every mouse event) and a guard that lets the release
// through each fail the same check.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const source = fs.readFileSync(path.join(TREE, 'juggler/protocol/PageHandler.js'), 'utf8');
const strip = text => text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/(^|[^:])\/\/[^\n]*/gm, '$1');

// The text of a method, from its name to the brace that closes it.
function methodText(code, name) {
  const at = code.search(new RegExp('^  (?:async )?' + name + '[(]', 'm'));
  assert.ok(at >= 0, name + ' is a method');
  const open = code.indexOf('{', code.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < code.length; i++) {
    if (code[i] === '{') depth++;
    else if (code[i] === '}' && --depth === 0)
      return code.slice(at, i + 1);
  }
  throw new Error('unbalanced method ' + name);
}

const CALL = /this\._pageTarget\.ensureContextMenuClosed\(\)/g;

// '' when the mouse path closes menus on the press only; else what is wrong.
function mouseClosesOnThePressOnly(handler) {
  const method = strip(methodText(handler, '_dispatchMouseEvent'));
  const calls = method.match(CALL) || [];
  if (calls.length !== 1)
    return 'the mouse path calls ensureContextMenuClosed ' + calls.length + ' times, not once';
  const guarded = /if \(([^()]*)\)\s*this\._pageTarget\.ensureContextMenuClosed\(\);/.exec(method);
  if (!guarded)
    return 'the call is not the body of a plain `if` on the type';
  const closes = new Function('type', 'return (' + guarded[1] + ');');
  const answer = Object.fromEntries(['mousedown', 'mouseup', 'mousemove'].map(type => [type, !!closes(type)]));
  if (!answer.mousedown)
    return 'the press does not close the menus';
  if (answer.mouseup)
    return 'the release closes the menus';
  if (answer.mousemove)
    return 'a move closes the menus';
  return '';
}

test('the mouse path closes menus on the press and on neither the release nor a move', () => {
  assert.equal(mouseClosesOnThePressOnly(source), '');
});

test('the wheel still closes menus, as the platform rolls popups up on it', () => {
  const wheel = strip(methodText(source, '_dispatchWheelEvent'));
  assert.equal((wheel.match(CALL) || []).length, 1);
  assert.doesNotMatch(wheel, /if \([^()]*\)\s*this\._pageTarget\.ensureContextMenuClosed/);
});

test('negative control: the call before every mouse event, or a guard that lets the release through, is found', () => {
  const guarded = /if \(type === 'mousedown'\)\s*this\._pageTarget\.ensureContextMenuClosed\(\);/;
  assert.match(source, guarded);
  // The handler as it was.
  assert.match(mouseClosesOnThePressOnly(source.replace(guarded, 'this._pageTarget.ensureContextMenuClosed();')), /plain `if`/);
  // A guard on anything but the press.
  for (const [guard, wrong] of [["type !== 'mousemove'", 'the release closes'], ["type !== 'mousedown'", 'the press does not'],
                                ["type === 'mousedown' || type === 'mouseup'", 'the release closes'],
                                ["true", 'the release closes']])
    assert.match(mouseClosesOnThePressOnly(source.replace(guarded, 'if (' + guard + ') this._pageTarget.ensureContextMenuClosed();')), new RegExp(wrong));
  // A second call, even a guarded one.
  assert.match(mouseClosesOnThePressOnly(source.replace(guarded, "$&\n      this._pageTarget.ensureContextMenuClosed();")), /2 times/);
});
