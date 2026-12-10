// How a picture's body is taken from shared memory when the response says it is there (src/native.ts fetchBody).
import assert from 'node:assert/strict';
import { test } from 'node:test';

// WebView2 as the page sees it: shared memory handed over with a token, and let go of again.
const listeners = [];
const released = [];
globalThis.window = {
  chrome: {
    webview: {
      postMessage() {},
      addEventListener(type, listener) { if (type === 'sharedbufferreceived') listeners.push(listener); },
      releaseBuffer(buffer) { released.push(buffer); },
    },
  },
};
const hand = (token, bytes) => {
  const buffer = new Uint8Array(bytes).buffer;
  listeners.forEach(l => l({ additionalData: { body: token }, getBuffer: () => buffer }));
  return buffer;
};
// The responses the program gives, by URL; and the headers each request came with.
const answers = new Map();
const asked = [];
globalThis.fetch = async (url, init) => {
  asked.push({ url, headers: init?.headers ?? {} });
  const a = answers.get(url);
  return a ? a() : new Response(null, { status: 404 });
};
const { fetchBody } = await import('../src/native.ts');
const bytesOf = async blob => [...new Uint8Array(await blob.arrayBuffer())];

test('a request asks for the body through shared memory', async () => {
  answers.set('u0', () => new Response(new Uint8Array([9, 9])));
  await fetchBody('u0');
  assert.equal(asked.at(-1).headers['X-Share-Body'], '1');
});

test('a body handed over after the response is taken from the memory, at its size and type, and the memory let go of', async () => {
  answers.set('u1', () => new Response('7', { headers: { 'X-Shared-Body': '7 3', 'X-Shared-Type': 'image/bmp' } }));
  const coming = fetchBody('u1');
  await new Promise(r => setTimeout(r, 10));
  const buffer = hand(7, [1, 2, 3, 0]);
  const blob = await coming;
  assert.deepEqual(await bytesOf(blob), [1, 2, 3]);
  assert.equal(blob.type, 'image/bmp');
  assert.ok(released.includes(buffer));
});

test('a body handed over before its response comes is kept for it', async () => {
  const buffer = hand(8, [4, 5]);
  answers.set('u2', () => new Response('8', { headers: { 'X-Shared-Body': '8 2', 'X-Shared-Type': 'image/png' } }));
  const blob = await fetchBody('u2');
  assert.deepEqual(await bytesOf(blob), [4, 5]);
  assert.equal(blob.type, 'image/png');
  assert.ok(released.includes(buffer));
});

test('a body that comes as the response is taken as it is', async () => {
  answers.set('u3', () => new Response(new Uint8Array([6, 7, 8]), { headers: { 'Content-Type': 'image/bmp' } }));
  assert.deepEqual(await bytesOf(await fetchBody('u3')), [6, 7, 8]);
});

test('nothing found is nothing', async () => {
  assert.equal(await fetchBody('nowhere'), null);
});

test('memory handed over for another purpose is left alone', async () => {
  const before = released.length;
  const buffer = new ArrayBuffer(4);
  listeners.forEach(l => l({ additionalData: { sceneFrames: 3 }, getBuffer: () => buffer }));
  assert.equal(released.length, before);
});
