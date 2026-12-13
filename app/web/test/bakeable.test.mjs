// What can be made key frames (src/editor/bakeable.ts): whose motions go by time alone, whether they come round, and whether
// the track that sets the value is free.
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
  cancelAnimationFrame: clearTimeout,
  chrome: { webview: { postMessage: m => m, addEventListener() {} } },
});
const { divides, swayOf, wavesOf } = await import('../src/editor/bakeable.ts');

const keys = (property, values, more = {}) => ({ kind: 'keys', property, keys: values.map((v, i) => ({ at: String(i * 4), value: String(v), ease: 'linear' })), ...more });
const extra = (id, property, values, more = {}) => keys(property, values, { add: 'true', id, ...more });
const scene = (motions, tracks = {}) => ({
  name: 'S', width: 1920, height: 1080, length: 12, still: 0, clips: [{ id: 'clip-1', name: '', length: '4' }], tracks,
  layers: [{ id: 'hair', kind: 'layer', name: 'Hair', named: true, attributes: { x: '100', rig: 'rig-1' }, mask: '', effects: [], motions }],
  camera: { motions: [] }, assets: [], settings: [{ id: 'much', kind: 'number', label: 'Much', default: '0.25', min: 0, max: 1 }],
});

const chain = { id: 'lock', name: 'Lock', named: true, stiff: false, on: '', bone: 0, joints: [[0, 0], [0, 1], [0, 2]], bones: ['', ''] };
const swaying = (values = {}, motions = [], more = []) => {
  const s = scene([]), layer = { ...s.layers[0], bones: [{ id: 'lock-1', values: { 'sway.strength': '4', 'sway.period': '6', ...values }, sways: true, motions }, ...more] };
  return [{ ...s, layers: [layer], rigs: { 'rig-1': [chain] } }, layer];
};

test('what goes by time alone can be made key frames', () => {
  const wave = (more = {}) => ({ kind: 'wave', property: 'x', amplitude: '5', period: '4', ...more }), of = { id: 'hair', property: 'x' };
  assert.equal(wavesOf(scene([]), of), null);
  assert.deepEqual(wavesOf(scene([wave()]), of), { of: [of], period: 4, set: false });
  // A wander never comes round, and neither do waves of several periods.
  assert.equal(wavesOf(scene([wave({ kind: 'wander' })]), of).period, 0);
  assert.equal(wavesOf(scene([wave(), wave({ period: '3' })]), of).period, 0);
  // Keys or a drive already set it; an additive track does not.
  assert.equal(wavesOf(scene([wave(), keys('x', [1, 2])]), of).set, true);
  assert.equal(wavesOf(scene([wave(), extra('track-1', 'x', [1, 2])]), of).set, false);
  assert.equal(wavesOf(scene([wave({ amplitude: '$much' })]), of), null);
  const sway = (...a) => { const [s, layer] = swaying(...a); return swayOf(s, layer, chain, 6); };
  assert.deepEqual(sway(), { of: [{ id: 'hair/lock-1', property: 'sway' }], period: 6, set: false });
  assert.equal(sway({}, [], [{ id: 'lock-2', values: {}, sways: false, motions: [keys('rotation', [1, 2])] }]).set, true);
  assert.equal(sway({ 'sway.strength': '$much' }), null);
  assert.equal(sway({}, [{ kind: 'drive', property: 'sway.strength', by: 'audio.bass', from: '0', to: '5' }]), null);
  assert.deepEqual([divides(6, 12), divides(12, 12), divides(5, 12), divides(24, 12), divides(0.1, 12)], [true, true, false, false, true]);
});
