// The tap writes its events on the pipe itself (juggler/nettap/JugglerNetRecord.cpp), past the check the Dispatcher makes on
// every event of JavaScript against juggler/protocol/Protocol.js. This is that check, made on the source: each writer of the
// C++ is run over every choice of its conditions, what it writes has to be JSON, and the JSON has to be what the schema says
// for the event. A field the schema does not have breaks the client; a field it requires and the tap leaves out breaks it too.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { load } from './_engine.mjs';

const ROOT = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = file => fs.readFileSync(path.join(ROOT, file), 'utf8').replace(/\r\n/g, '\n');

const { t, checkScheme } = load('protocol/PrimitiveTypes.js', {}, ['t', 'checkScheme']);
const { protocol } = load('protocol/Protocol.js', { ChromeUtils: { importESModule: () => ({ t }) } }, ['protocol']);
const EVENTS = protocol.domains.Network.events;

// The statements of the function whose signature starts with `signature`, one string each.
function statementsOf(source, signature) {
  const at = source.indexOf(signature);
  assert.ok(at >= 0, 'no function ' + signature);
  const body = source.slice(source.indexOf('{\n', at) + 2, source.indexOf('\n}\n', at));
  const statements = [];
  let pending = '';
  for (const line of body.split('\n').map(text => text.trim())) {
    if (!line || line.startsWith('//'))
      continue;
    pending = pending ? pending + ' ' + line : line;
    if (/[;{}]$/.test(pending)) {
      statements.push(pending);
      pending = '';
    }
  }
  return statements;
}

// The statements as a tree of writes, conditions and loops.
function treeOf(statements) {
  let conditions = 0;
  const stack = [{ list: [] }];
  for (const statement of statements) {
    const top = stack[stack.length - 1];
    if (/^if \(.*\) \{$/.test(statement)) {
      const node = { condition: conditions++, then: [], other: [] };
      top.list.push(node);
      stack.push({ node, list: node.then });
    } else if (/^for \(.*\) \{$/.test(statement)) {
      const node = { loop: [] };
      top.list.push(node);
      stack.push({ node, list: node.loop });
    } else if (statement === '} else {') {
      top.list = top.node.other;
    } else if (statement === '}') {
      stack.pop();
    } else {
      top.list.push({ statement });
    }
  }
  return { list: stack[0].list, conditions };
}

// What each way of writing puts out, with any value of its type. A statement that is none of these is one this test does
// not know how to read, and it says so.
function writersWith(header) {
  return [
    [/^aOut\.AppendLiteral\("((?:\\.|[^"\\])*)"\);$/, match => JSON.parse(`"${match[1]}"`)],
    [/^aOut\.Append\('(.)'\);$/, match => match[1]],
    [/^Append(?:Text|Bytes)\(aOut, [^;]*\);$/, () => '"s"'],
    [/^AppendBool\(aOut, [^;]*\);$/, () => 'true'],
    [/^AppendNumber\(aOut, [^;]*\);$/, () => '1.5'],
    [/^aOut\.AppendInt\([^;]*\);$/, () => '1'],
    [/^AppendHeader\(aOut, \w+, \w+\);$/, () => header],
    [/^AppendReceivedHeaders\(aOut, [^;]*\);$/, () => `[${header}]`],
    [/^(?:bool first = true|aFirst = false);$/, () => ''],
  ];
}

// The text a tree writes when the conditions whose bit is set in `choice` are true. A loop writes once.
function textOf(list, choice, writers) {
  return list.map(node => {
    if (node.statement) {
      const writer = writers.find(([pattern]) => pattern.test(node.statement));
      if (!writer)
        throw new Error('not a write this test knows: ' + node.statement);
      return writer[1](node.statement.match(writer[0]));
    }
    if (node.loop)
      return textOf(node.loop, choice, writers);
    return textOf(choice & (1 << node.condition) ? node.then : node.other, choice, writers);
  }).join('');
}

// What differs between the writers of `cpp` and the schema of the events, and the keys each event is written with over all
// the choices. `declarations` is the header of `cpp`: it names the event of each writer.
function compare(cpp, declarations) {
  const problems = new Set();
  const keys = {};
  // One header as AppendHeader writes the first of a list.
  const oneHeader = textOf(treeOf(statementsOf(cpp, 'void AppendHeader(')).list, 0, writersWith(''));
  // AppendReceivedHeaders writes a list of headers and nothing else.
  const received = statementsOf(cpp, 'void AppendReceivedHeaders(').filter(s => /aOut|AppendHeader/.test(s));
  for (const statement of received) {
    if (!/^(?:aOut\.Append\('[[\]]'\);|AppendHeader\(aOut, \w+, first\);)$/.test(statement))
      problems.add('AppendReceivedHeaders writes something else than headers: ' + statement);
  }
  for (const [, fields, name] of declarations.matchAll(/struct (Net\w+Fields) \{\s*static constexpr char kName\[\] = "Network\.(\w+)";/g)) {
    keys[name] = new Set();
    const tree = treeOf(statementsOf(cpp, `void AppendParams(nsACString& aOut, const NetRecordHead& aHead, const ${fields}&`));
    for (let choice = 0; choice < 1 << tree.conditions; ++choice) {
      // A write this test cannot read throws; what it writes and is not JSON is a difference of the source.
      const text = '{' + textOf(tree.list, choice, writersWith(oneHeader)) + '}';
      let params;
      try {
        params = JSON.parse(text);
      } catch (error) {
        problems.add(`${name}: ${error.message}`);
        continue;
      }
      Object.keys(params).forEach(key => keys[name].add(key));
      const details = {};
      if (!EVENTS[name])
        problems.add(`${name}: no such event in the schema`);
      else if (!checkScheme(EVENTS[name], params, details))
        problems.add(`${name}: ${details.error}`);
    }
  }
  return { problems: [...problems], keys };
}

const cpp = read('nettap/JugglerNetRecord.cpp');
const declarations = read('nettap/JugglerNetRecord.h');

test('every event the tap writes is the event of the schema, whatever its conditions', () => {
  const { problems, keys } = compare(cpp, declarations);
  assert.deepEqual(Object.keys(keys).sort(), Object.keys(EVENTS).sort(), 'one writer for each event of the network');
  // One choice writes what the schema refuses: an errorCode of null, which NetTap::ErrorText leaves when its client did not
  // answer. JavaScript names every status of a failure (Helper.getNetworkErrorStatusText), so no request gets there.
  assert.equal(problems.length, 1, problems.join('\n'));
  assert.match(problems[0], /^requestFailed: Expected "<root>\.errorCode" to be \|string\|; found \|object\| `null`/);
  // What the schema lets a request have and the tap never writes: a navigation is a request of JavaScript's road.
  const neverWritten = Object.fromEntries(Object.entries(EVENTS)
      .map(([name, scheme]) => [name, Object.keys(scheme).filter(key => !keys[name].has(key))]));
  assert.deepEqual(neverWritten, { requestWillBeSent: ['navigationId'], responseReceived: [], requestFinished: [], requestFailed: [] });
});

test('the comparison sees a field renamed, a value of another type, a lost comma and a write it cannot read', () => {
  const problemsWith = (from, to) => {
    assert.ok(cpp.includes(from), 'the source no longer has ' + from);
    return compare(cpp.replace(from, to), declarations).problems.filter(problem => !problem.includes('errorCode')).join('\n');
  };
  assert.match(problemsWith('\\"fromCache\\":', '\\"cached\\":'), /responseReceived: .*fromCache/);
  assert.match(problemsWith('AppendBool(aOut, aFields.mFromServiceWorker);', 'aOut.AppendInt(aFields.mFromServiceWorker);'),
      /responseReceived: .*fromServiceWorker.*boolean/);
  assert.match(problemsWith('",\\"status\\":"', '"\\"status\\":"'), /responseReceived: .*JSON/);
  assert.throws(() => problemsWith('AppendBool(aOut, aFields.mFromCache);', 'AppendOther(aOut, aFields.mFromCache);'),
      /not a write this test knows/);
});
