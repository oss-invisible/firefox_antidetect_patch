// StealthNavigationLoad is built in nsDocShell::InternalLoad right before DoURILoad and takes only the docshell and the
// load state: it is a javascript: URL (the scheme of the load state's URI) that it does not notify for. A same-document
// navigation must never reach it, and InternalLoad's own text is what keeps it away: `sameDocument` is declared once, is
// named once more, in the condition of the `if (sameDocument)` block (so nothing writes it or takes it by reference),
// and that block ends with a return of its own, so every path through it leaves InternalLoad. This reads the text of
// InternalLoad and proves that, so a Mozilla change that lets a same-document load go on to DoURILoad turns this red
// instead of notifying a navigation that never leaves the document.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const SOURCE = fs.readFileSync(path.join(TREE, 'docshell/base/nsDocShell.cpp'), 'utf8');

function internalLoad(text) {
  const start = text.indexOf('nsresult nsDocShell::InternalLoad(nsDocShellLoadState* aLoadState,');
  assert.ok(start > 0, 'InternalLoad is gone from nsDocShell.cpp');
  return text.slice(start, text.indexOf('\n}\n', start));
}

// The `if (sameDocument)` block: from its opening line to its closing brace, both at two spaces.
function sameDocumentBlock(body) {
  const start = body.indexOf('\n  if (sameDocument) {\n');
  if (start < 0) return { start, end: -1, text: '' };
  const end = body.indexOf('\n  }\n', start);
  return { start, end, text: body.slice(start, end) };
}

// The reasons `sameDocument` is false at the hook, as a list of what is wrong (empty: it is proved).
function whatIsNotProved(body) {
  const wrong = [];
  const named = body.split('\n').map(l => l.replace(/\/\/.*$/, '')).filter(l => /\bsameDocument\b/.test(l));
  if (named.length !== 2 || !/^\s*bool sameDocument =/.test(named[0]) || named[1] !== '  if (sameDocument) {') {
    wrong.push('sameDocument is named outside its declaration and the condition of its block');
  }
  const block = sameDocumentBlock(body);
  if (block.end < 0 || !/\n    return rv;$/.test(block.text)) wrong.push('the block does not end with a return of its own');
  const hook = body.indexOf('StealthNavigationLoad stealthLoad(this, aLoadState);');
  if (hook < 0 || block.end < 0 || hook < block.end) wrong.push('the hook is not after the same-document block');
  return wrong;
}

test('InternalLoad returns before the hook whenever sameDocument is true, and nothing writes it', () => {
  assert.deepEqual(whatIsNotProved(internalLoad(SOURCE)), []);
});

test('negative control: a block that does not return, or a write of sameDocument, is not proved', () => {
  const body = internalLoad(SOURCE);
  const block = sameDocumentBlock(body);
  const withBlock = text => body.slice(0, block.start) + text + body.slice(block.end);
  const mutations = {
    'no return': withBlock(block.text.replace(/\n    return rv;$/, '\n    rv = rv;')),
    'a return under a condition': withBlock(block.text.replace(/\n    return rv;$/, '\n    if (NS_FAILED(rv)) {\n      return rv;\n    }')),
    'a later write': body.replace('  const bool isJavaScript =', '  sameDocument = true;\n  const bool isJavaScript ='),
    'a write through a reference': body.replace('sameDocumentNavigationState);', 'sameDocumentNavigationState, sameDocument);'),
  };
  for (const [name, mutated] of Object.entries(mutations)) {
    assert.notEqual(mutated, body, `the mutation did not apply: ${name}`);
    assert.notDeepEqual(whatIsNotProved(mutated), [], name);
  }
});

test('the hook takes the docshell and the load state only', () => {
  const body = internalLoad(SOURCE);
  assert.equal([...body.matchAll(/StealthNavigationLoad stealthLoad\(this, aLoadState\);/g)].length, 1);
});
