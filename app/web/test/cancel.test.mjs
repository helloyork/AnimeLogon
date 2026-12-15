// Esc during a drag on the stage: whatever was dragged, the native side is told to put back the gesture, and
// nothing more of it is sent (src/editor/scenepointer.ts, scene.ts liveEdits).
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser: its window's listeners, and the native side, which answers every edit.
const listeners = new Map(), sent = [];
let hear = () => {};
// The page's clock would keep the test from ending.
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
class KeyboardEvent { constructor(key) { Object.assign(this, { type: 'keydown', key }); } stopPropagation() {} preventDefault() {} }
const on = (type, f) => listeners.set(type, [...(listeners.get(type) ?? []), f]);
const off = (type, f) => listeners.set(type, (listeners.get(type) ?? []).filter(x => x !== f));
const media = { matches: false, addEventListener() {}, addListener() {} };
Object.assign(globalThis, {
  KeyboardEvent,
  window: globalThis,
  addEventListener: on,
  removeEventListener: off,
  matchMedia: () => media,
  location: { search: '?window=editor', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  chrome: {
    webview: {
      postMessage(m) {
        sent.push(m);
        if (m.op === 'projectEdit') setTimeout(() => hear({ data: { type: 'projectAnswer', seq: m.seq, ok: true, made: [], why: '' } }), 1);
        if (m.op === 'projectHit') setTimeout(() => hear({ data: { type: 'projectHit', seq: m.seq, layers: ['hair'] } }), 5);
      },
      addEventListener: (_, f) => { hear = f; },
    },
  },
});
const fire = (type, e) => [...(listeners.get(type) ?? [])].forEach(f => f(e));
const pointer = (type, x, y) => ({ type, clientX: x, clientY: y, button: 0, buttons: 1, stopPropagation() {}, preventDefault() {} });
const wait = ms => new Promise(done => setTimeout(done, ms));
const { dragValue } = await import('../src/editor/scenepointer.ts');
const { liveEdits } = await import('../src/editor/scene.ts');
await import('../src/store.ts');

const put = value => [{ do: 'effectSet', effect: 'water-1', values: { horizon: value } }];
function drag() {
  sent.length = 0;
  dragValue({ x: 10, y: 10 }, pointer('pointerdown', 10, 10), put, to => String(to.x));
}

test('a drag that is let go writes its last step', async () => {
  drag();
  fire('pointermove', pointer('pointermove', 30, 10));
  await wait(0);
  fire('pointermove', pointer('pointermove', 50, 10));
  fire('pointerup', pointer('pointerup', 50, 10));
  await wait(10);
  assert.ok(sent.every(m => m.op === 'projectEdit'));
  assert.deepEqual(sent.at(-1).edits, put('50'));
  assert.ok(!sent.at(-1).live);
});

test('Esc puts the gesture back and sends nothing after that', async () => {
  drag();
  fire('pointermove', pointer('pointermove', 30, 10));
  await wait(0);
  fire('pointermove', pointer('pointermove', 50, 10));
  fire('keydown', new KeyboardEvent('Escape'));
  fire('pointermove', pointer('pointermove', 70, 10));
  fire('pointerup', pointer('pointerup', 70, 10));
  await wait(10);
  const edits = sent.filter(m => m.op === 'projectEdit');
  assert.ok(edits.length && edits.every(m => m.live));
  assert.equal(sent.filter(m => m.op === 'cancel').length, 1);
  assert.deepEqual([sent.at(-1).op, sent.at(-1).gesture], ['cancel', edits[0].gesture]);
});

test('Esc before the first step is drawn sends nothing at all', async () => {
  drag();
  fire('pointermove', pointer('pointermove', 30, 10));
  fire('keydown', new KeyboardEvent('Escape'));
  await wait(10);
  assert.deepEqual(sent, []);
});

test('a gesture given up without a step has nothing to put back', () => {
  sent.length = 0;
  liveEdits().cancel();
  assert.deepEqual(sent, []);
});
