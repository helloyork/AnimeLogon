// The language server's messages on the wire, and which documents it is told of.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { frame, servesFile, unframe } from '../../lspwire';

test('a message framed comes back whole, however the bytes arrive', () => {
  const message = { jsonrpc: '2.0', id: 1, method: 'textDocument/hover', params: { text: 'déjà 時計' } };
  const bytes = Buffer.concat([frame(message), frame({ jsonrpc: '2.0', method: 'exit' })]);
  // Byte by byte: nothing until a message is whole, and characters split across reads stay whole.
  let rest: Buffer = Buffer.alloc(0);
  const got: unknown[] = [];
  for (const b of bytes) {
    const r = unframe(Buffer.concat([rest, Buffer.from([b])]));
    assert.equal(r.bad, false);
    got.push(...r.messages);
    rest = r.rest;
  }
  assert.deepEqual(got, [message, { jsonrpc: '2.0', method: 'exit' }]);
  assert.equal(rest.length, 0);
});

test('bytes that are not a message are said to be so', () => {
  assert.equal(unframe(Buffer.from('Hello: there\r\n\r\n{}')).bad, true);
  assert.equal(unframe(Buffer.from('Content-Length: 3\r\n\r\n{x')).bad, false);  // not whole yet
  assert.equal(unframe(Buffer.from('Content-Length: 3\r\n\r\n{x}')).bad, true);  // whole, and not JSON
});

test('the documents of projects are told to the server', () => {
  assert.equal(servesFile('D:\\w\\clock\\component.alc', 'animelogon-component'), true);
  assert.equal(servesFile('D:\\w\\clock\\feed.alc', 'plaintext'), true);
  assert.equal(servesFile('D:\\w\\evening\\theme.xml', 'xml'), true);
  assert.equal(servesFile('D:\\w\\harbour\\plugin.xml', 'xml'), true);
  assert.equal(servesFile('D:\\w\\todo\\lib\\sync.lua', 'lua'), true);
  assert.equal(servesFile('D:\\w\\todo\\notes.md', 'markdown'), false);
  assert.equal(servesFile('D:\\w\\todo\\other.xml', 'xml'), false);
});
