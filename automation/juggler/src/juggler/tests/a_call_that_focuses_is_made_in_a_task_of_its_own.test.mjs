// RULE: what the client does to a page with a script, where a user's gesture reaches the page from C++, is done in a task of
// the event loop, with no script of ours below it.
//
// A focus, a blur or a selection of the client is a function of the utility world (`Runtime.callFunction`, asked with
// `inATaskOfItsOwn`); the files of an input and the value of a color or of a range are commands of their own. All of them
// used to run from the handler of the command, inside a level of microtasks: the listeners the page had on `focus`,
// `input` and `change` got no checkpoint between one and the next, which a user's click, Tab, picker or drag gives them.
//
// What this test does: the real `_callFunction`, `_setFileInputFiles`, `_setUserInput`, `_insertText` and
// `_inATaskOfItsOwn` out of PageAgent.js, with a thread manager whose tasks the test runs itself. The microtasks of the
// page are the engine's and are read by the e2e of the wrapper.
//
// Red on the code as it was: the function is called, the files are set and the value is committed before any task has run.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { settle } from './_turns.mjs';
import { TASK_HELPER, manualTasks } from './_task.mjs';

const source = fs.readFileSync(new URL('../content/PageAgent.js', import.meta.url), 'utf8');

// The method whose definition starts with `header`; `otherwise` for a source without it (the code as it was), so that the
// tests fail on what they assert.
function bodyOf(header, otherwise) {
  const at = source.indexOf(header);
  if (at < 0 && otherwise)
    return otherwise;
  assert.ok(at >= 0, header + ' is in PageAgent.js');
  const open = source.indexOf('{', source.indexOf(')', at));
  let depth = 0;
  for (let i = open; i < source.length; i++) {
    if (source[i] === '{') depth++;
    else if (source[i] === '}' && --depth === 0)
      return source.slice(at, i + 1);
  }
  throw new Error('unbalanced ' + header);
}

// What the table of commands did before: the call of the runtime, at once.
const CALL_AT_ONCE = 'async _callFunction(options) { return await this._runtime.callFunction(options); }';
const USER_VALUE_TYPES = new Set(['number', 'date', 'time', 'datetime-local', 'month', 'week', 'color', 'range']);

function page({isolated = true} = {}) {
  const manual = manualTasks();
  const log = [];
  let inTask = false;
  const note = what => log.push([what, inTask]);
  const object = new Function('Services', 'kUserValueTypes', 'return {\n' + [
    TASK_HELPER, bodyOf('async _callFunction(', CALL_AT_ONCE), bodyOf('async _setFileInputFiles('),
    bodyOf('async _setUserInput('), bodyOf('\n  _fireAsFirefoxDoes('), bodyOf('async _insertText('), bodyOf('\n  _takesNoUserInput(', '_takesNoUserInput() { return 0; }'),
  ].join(',\n') + '\n};')(manual.Services, USER_VALUE_TYPES);

  const win = {
    HTMLInputElement: {isInstance: element => !!element.isInput},
    HTMLTextAreaElement: {isInstance: () => false},
    File: {createFromFileName: async path => path},
    Event: class { constructor(type) { this.type = type; } },
  };
  object._runtime = {
    findExecutionContext: () => ({_isIsolatedWorldContext: () => isolated}),
    // As the real one: the function is applied before the first await.
    callFunction: async ({functionDeclaration}) => {
      note('call:' + functionDeclaration);
      return {result: {value: functionDeclaration}};
    },
  };
  object._frameTree = {mainFrame: () => ({
    textInputProcessor: () => ({setNextKeyBirth() {}, commitCompositionWith: text => note('text:' + text)}),
    domWindow: () => ({browsingContext: {top: {id: 7}}}),
  })};

  const control = type => {
    let value = 'before';
    return {
      isInput: true,
      type,
      documentGlobal: win,
      mozIsTextField: () => false,
      getAttributeNames: () => [],
      ownerDocument: {
        createElement: () => ({setAttribute() {}, value: ''}),
        notifyUserGestureActivation: () => note('activation'),
      },
      get value() { return value; },
      set value(next) { value = next; note('value:' + next); },
      setUserInput(next) { value = next; note('setUserInput:' + next); },
      dispatchEvent: event => note(event.type),
      dateTimeBoxElement: type === 'date' ? {dispatchEvent: event => note(event.type)} : undefined,
      mozSetDndFilesAndDirectories: files => note('files:' + files.join()),
    };
  };

  return {
    log,
    tasks: manual.tasks,
    run() {
      const task = manual.tasks.shift();
      if (!task)
        return;
      inTask = true;
      try { task(); } finally { inTask = false; }
    },
    call: params => object._callFunction({executionContextId: 'c', args: [], ...params}),
    files: paths => {
      const element = control('file');
      object._xrayElement = () => element;
      return object._setFileInputFiles({frameId: 'f', objectId: 'o', files: paths});
    },
    commit: (type, value) => {
      const element = control(type);
      object._xrayElement = () => element;
      return object._setUserInput({frameId: 'f', objectId: 'o', value});
    },
    text: text => object._insertText({text}),
  };
}

test('a call that says so is made in a task of its own, and answers with what the function gave', async () => {
  const w = page();
  let answer;
  const sent = w.call({inATaskOfItsOwn: true, functionDeclaration: 'focus'}).then(given => answer = given);
  assert.deepEqual(w.log, [], 'nothing is called from the handler of the command');
  await settle();
  assert.equal(answer, undefined, 'no answer before the task has run');
  w.run();
  await sent;
  assert.deepEqual(w.log, [['call:focus', true]]);
  assert.deepEqual(answer, {result: {value: 'focus'}});
});

test('a call that does not say so is made from the handler', () => {
  const w = page();
  w.call({functionDeclaration: 'read'});
  assert.deepEqual(w.log, [['call:read', false]]);
  assert.equal(w.tasks.length, 0);
});

test('a task of its own is refused to the world of the page', async () => {
  const w = page({isolated: false});
  const refused = assert.rejects(w.call({inATaskOfItsOwn: true, functionDeclaration: 'focus'}), /utility world/);
  w.run();
  await refused;
  assert.deepEqual(w.log, [], 'the function is not called');
});

test('the files of an input: the activation and the files in one task', async () => {
  const w = page();
  const sent = w.files(['a', 'b']);
  await settle();
  assert.deepEqual(w.log, [], 'nothing before the task');
  assert.equal(w.tasks.length, 1);
  w.run();
  await sent;
  assert.deepEqual(w.log, [['activation', true], ['files:a,b', true]]);
});

test('a color and a range are committed in one task, input and change one after the other', async () => {
  for (const [type, expected] of [
    ['color', ['setUserInput:#ff0000', 'change']],
    ['range', ['value:#ff0000', 'input', 'change']],
  ]) {
    const w = page();
    const sent = w.commit(type, '#ff0000');
    assert.deepEqual(w.log, [], type + ': nothing before the task');
    assert.equal(w.tasks.length, 1, type);
    w.run();
    assert.deepEqual(await sent, {changed: true});
    assert.deepEqual(w.log, expected.map(what => [what, true]), type);
  }
});

test('a date is committed from the handler, as the datetime box commits it from its own script', async () => {
  const w = page();
  const sent = w.commit('date', '2026-01-02');
  assert.deepEqual(w.log, [['setUserInput:2026-01-02', false], ['MozDateTimeValueChanged', false]]);
  assert.equal(w.tasks.length, 0);
  assert.deepEqual(await sent, {changed: true});
});

test('the command after a call in a task of its own is done after it', async () => {
  const w = page();
  const sent = [w.call({inATaskOfItsOwn: true, functionDeclaration: 'focus'}), w.text('a')];
  assert.equal(w.tasks.length, 2);
  w.run();
  w.run();
  await Promise.all(sent);
  assert.deepEqual(w.log, [['call:focus', true], ['text:a', true]]);
});

// The order holds only for a client that waits: a command served from its own handler overtakes a call still waiting for
// its task. The client's calls of this kind are synchronous; one sent without waiting for the answer would lose the order.
test('a command served from its handler, sent without waiting, overtakes a call that waits for its task', async () => {
  const w = page();
  const sent = w.call({inATaskOfItsOwn: true, functionDeclaration: 'focus'});
  await w.call({functionDeclaration: 'read'});
  w.run();
  await sent;
  assert.deepEqual(w.log, [['call:read', false], ['call:focus', true]]);
});
