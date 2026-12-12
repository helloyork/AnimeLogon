// What a layer can be attached to, what that is called, and which layers an edit left attached to nothing
// (src/editor/attaching.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser.
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} };
Object.assign(globalThis, {
  window: globalThis,
  addEventListener() {},
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '?window=editor', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  chrome: { webview: { postMessage: () => {}, addEventListener() {} } },
});
const { attachedName, attachedTo, bonesFor, holdersFor, loosened } = await import('../src/editor/attaching.ts');
const { layerRows } = await import('../src/editor/layerrows.ts');

const layer = (id, more = {}) => ({ id, kind: 'layer', name: id.toUpperCase(), named: true, attributes: {}, mask: '', effects: [], motions: [], ...more });
const rigged = (id, attach) => layer(id, { attributes: { rig: 'bones', ...(attach ? { attach } : {}) } });
const on = (id, attach, more = {}) => layer(id, { attributes: { attach, ...more } });
const chain = (id, name, bones, joints) => ({ id, name, named: true, stiff: false, on: '', bone: 0, joints, bones });
const scene = (...layers) => ({
  name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [], settings: [], clips: [], layers,
  rigs: { bones: [chain('torso', 'Body', ['', 'Head'], [[0.5, 1], [0.5, 0.6], [0.5, 0.2]]), chain('bones-2', 'Hair', [], [[0.8, 0.2], [0.8, 0.7]])] },
});
const ids = list => list.map(l => l.id);

test('a layer goes on any with bones, the topmost first, but none that goes with it', () => {
  const s = scene(rigged('face'), rigged('hand', 'face/torso-2'), layer('patch'), layer('box', { kind: 'group', layers: [rigged('in')] }));
  assert.deepEqual(ids(holdersFor(s, ['patch'])), ['in', 'hand', 'face']);
  assert.deepEqual(ids(holdersFor(s, ['face'])), ['in']);
  assert.deepEqual(ids(holdersFor(s, ['hand'])), ['in', 'face']);
  assert.deepEqual(ids(holdersFor(s, ['box'])), ['hand', 'face']);
  assert.deepEqual(ids(holdersFor(s, ['patch', 'hand'])), ['in', 'face']);
});

test('what is in an attached group goes only on layers of that group, and not round through it', () => {
  const s = scene(rigged('face'), layer('box', { kind: 'group', attributes: { attach: 'face' }, layers: [rigged('in'), layer('patch')] }), rigged('far'));
  assert.deepEqual(ids(holdersFor(s, ['patch'])), ['in']);
  assert.deepEqual(ids(holdersFor(s, ['face'])), ['far']);
  assert.deepEqual(ids(holdersFor(s, ['box'])), ['far', 'face']);
});

test('what it is attached to is said by the names the person gave', () => {
  const s = scene(rigged('face'), on('a', 'face/torso-2'), on('b', 'face'), layer('c'), on('d', 'face/bones-2-1'));
  assert.deepEqual(s.layers.map(l => attachedName(l, s)), ['', 'FACE › Head', 'FACE', '', 'FACE › Hair']);
  assert.deepEqual(attachedTo(s.layers[1]), { layer: 'face', bone: 'torso-2' });
  assert.deepEqual(bonesFor(s.layers[0], s).map(b => b.id), ['torso-1', 'torso-2', 'bones-2-1']);
});

test('layers an edit leaves attached to nothing are found, not those it takes away', () => {
  const was = scene(rigged('face'), on('a', 'face/torso-2'), layer('box', { kind: 'group', layers: [on('b', 'face')] }), on('c', 'face'), layer('d'));
  assert.deepEqual(ids(loosened(was, scene(layer('a'), layer('box', { kind: 'group', layers: [layer('b')] }), layer('d')))), ['a', 'b']);
  assert.deepEqual(loosened(was, scene(rigged('face'), on('a', 'face/bones-2-1'))), []);
  assert.deepEqual(loosened(null, was), []);
});

test('a lowest layer that fills what it is attached to is no background', () => {
  const s = scene(on('a', 'face', { full: 'true' }), rigged('face'));
  assert.deepEqual(layerRows([], s, new Set(['face'])).map(r => r.key), ['face', 'a', '#ground']);
});
