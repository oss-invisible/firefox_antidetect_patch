/// Every branch of NrSocketBase::CreateSocket that makes a socket of a PeerConnection is listed here with the process it runs in, what
// it does and the test that proves the road of what it makes. Upstream moves these branches: in Firefox 162 the socket-process branch is
// gone and the content branch makes every UDP socket over IPC, so a rule of ours that stood there ("a socket with a proxy config is
// rejected in content") turned into "no PeerConnection has UDP", and the socket the parent makes for it had no road at all. A branch
// that appears, disappears or changes what it makes changes this list, and naming the test that proves its road comes with it.
//
// STEALTH-HOOK(network/proxy-udp)
// Behaviour: dom/media/webrtc/transport/test/gtest/TestStealthNrSocketBirth.cpp, TestStealthTcpProxyRoad.cpp,
// TestStealthPcSocketOfTheParent.cpp.
//
// Run: node --test juggler/tests/*.test.mjs

import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const TREE = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const read = rel => fs.readFileSync(path.join(TREE, rel), 'utf8');
const T = 'dom/media/webrtc/transport/';
const PRSOCK = T + 'nr_socket_prsock.cpp';
const GTESTS = T + 'test/gtest/';

const PARENT = 'XRE_IsParentProcess()';
const CONTENT = `!(${PARENT})`;
const TCP = 'addr->protocol == IPPROTO_TCP';

// [where the branch is, what it does, the test that proves the road of the socket it makes (null: it makes none)]
const BRANCHES = [
  [['IsForbiddenAddress(addr)'], 'ABORT(R_REJECTED)', null],
  [['config && config->GetForceProxy() && addr->protocol == IPPROTO_UDP'], 'ABORT(R_REJECTED)', null],
  [[PARENT], 'new StealthNrSocket(config)',
    'StealthNrSocketBirth.ASocketOfAPeerConnectionBehindAProxyThatCarriesNoUdpSendsNothingDirect'],
  [[CONTENT, TCP], 'new NrTcpSocket(config)', 'StealthTcpProxyRoad.ALookupThatFailedNeverOpensThePlainSocket'],
  [[CONTENT, `!(${TCP})`], 'StealthNotePcSocketContext(config)', null],
  [[CONTENT, `!(${TCP})`], 'new NrUdpSocketIpc()',
    'StealthPcSocketOfTheParent.ASocketOfAContextWithASocks5RoadSendsThroughTheRelayAndNowhereElse'],
];

// The branches of the function as written: the conditions around each line that rejects, makes a socket or calls ours.
function branches() {
  const text = read(PRSOCK);
  const start = text.indexOf('int NrSocketBase::CreateSocket(');
  assert.ok(start > 0, 'CreateSocket is gone');
  const lines = text.slice(start, text.indexOf('\n}\n', start)).split('\n')
    .map(l => l.replace(/\s*\/\/.*$/, '').trim()).filter(l => l);
  const stack = [];
  const found = [];
  for (const line of lines.slice(lines.findIndex(l => l.endsWith('{')) + 1)) {
    let m;
    if ((m = line.match(/^if \((.*)\) \{$/)))
      stack.push(m[1]);
    else if ((m = line.match(/^\} else if \((.*)\) \{$/)))
      stack.push(`!(${stack.pop()})`, m[1]);
    else if (line === '} else {')
      stack.push(`!(${stack.pop()})`);
    else if (line === '}')
      stack.pop();
    else if ((m = line.match(/^if \((.*)\) (ABORT\(R_\w+\));$/)))
      found.push([[...stack, m[1]], m[2]]);
    else if ((m = line.match(/^ABORT\(R_\w+\)/)))
      found.push([[...stack], m[0]]);
    else if ((m = line.match(/new \w+\([^)]*\)|^Stealth\w+\([^)]*\)/)))
      found.push([[...stack], m[0]]);
    else
      assert.doesNotMatch(line, /\bSocket\w*\(|^(if|switch|for|while)\b.*\bsock\b/, `a line of CreateSocket this census does not read: ${line}`);
  }
  return found;
}

test('the branches of CreateSocket are the ones declared here: each socket is made on a road a test proves', () => {
  assert.deepEqual(branches(), BRANCHES.map(([when, does]) => [when, does]));
});

test('the test that proves the road of each branch exists', () => {
  const gtests = fs.readdirSync(path.join(TREE, GTESTS)).filter(f => f.endsWith('.cpp')).map(f => read(GTESTS + f)).join('\n');
  for (const [, does, proof] of BRANCHES) {
    if (!proof) {
      assert.doesNotMatch(does, /^new /, `${does} makes a socket with no test of its road`);
      continue;
    }
    const [suite, name] = proof.split('.');
    assert.match(gtests, new RegExp(`TEST\\(${suite}, ${name}\\)`), `${proof} is not a test of the engine`);
  }
});

// A socket made somewhere else than CreateSocket would have no road and no census: the accepted TCP socket is the one there is.
test('no socket of a PeerConnection is made outside CreateSocket but the accepted TCP socket of NrSocket', () => {
  const made = [];
  const walk = dir => {
    for (const entry of fs.readdirSync(path.join(TREE, dir), { withFileTypes: true })) {
      const rel = `${dir}/${entry.name}`;
      if (entry.isDirectory()) {
        if (entry.name !== 'test' && entry.name !== 'third_party' && entry.name !== 'libwebrtc')
          walk(rel);
      } else if (rel.endsWith('.cpp')) {
        for (const m of read(rel).matchAll(/\bnew (?:mozilla::)?((?:Stealth)?Nr(?:Udp|Tcp)?Socket(?:Ipc)?)\b/g))
          made.push(`${rel}: ${m[1]}`);
      }
    }
  };
  walk('dom/media/webrtc');
  assert.deepEqual(made.sort(), [
    `${PRSOCK}: NrSocket`,
    `${PRSOCK}: NrTcpSocket`,
    `${PRSOCK}: NrUdpSocketIpc`,
    `${PRSOCK}: StealthNrSocket`,
  ]);
});
