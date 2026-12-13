// The physics of a chain (src/editor/physics.ts): what its edits say, its weight where it is one for all its tracks, and
// what does not come round with the timeline made key frames that do.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser; what it sends the native side is kept.
const posted = [];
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
  chrome: { webview: { postMessage: m => posted.push(m), addEventListener() {} } },
});
const { setState, getState } = await import('../src/store.ts');
const { HANGS, looseBakes, nextNature, physicsBesideEdits, physicsOf, weighAll, weightOfAll } = await import('../src/editor/physics.ts');
const { strengthAt } = await import('../src/editor/strengths.ts');
const { stepOf } = await import('../src/editor/steps.ts');

const chain = (id, x) => ({ id, name: id, named: false, stiff: false, on: 'rest', bone: 0, joints: [[x, 0.1], [x, 0.5], [x, 0.9]] });
const track = (id, more = {}) => ({ kind: 'keys', property: 'rotation', add: 'true', id, keys: [{ at: '0', value: '0' }], ...more });
const bones = (one = {}, two = {}, more = []) => [
  { id: 'rest-1', values: {}, sways: true, motions: [{ kind: 'wander', property: 'rotation', amplitude: '2', period: '5' }] },
  { id: 'bone-1-1', values: {}, sways: false, motions: [track('track-1', one), ...more] },
  { id: 'bone-1-2', values: {}, sways: false, motions: [track('track-2', two)] },
];
const layer = { id: 'cut-1', kind: 'layer', name: 'Figure', named: true, attributes: { rig: 'rig-1' }, mask: '', effects: [], motions: [], bones: bones() };
const rest = { id: 'rest', name: 'Torso', named: false, stiff: true, on: '', bone: 0, joints: [[0.5, 0], [0.5, 1]] };
const chains = [rest, chain('bone-1', 0.3), chain('bone-2', 0.6)];
const hangs = { elasticity: 0.15, damping: 0.5, gravity: 0.8, direction: 70, inertia: 1.2 };
const physics = { ...hangs, tracks: ['track-1', 'track-2'], old: false, changed: false, loose: [], left: [] };
const put = (bonesNow, more = {}) => {
  const scene = { name: 's', width: 1920, height: 1080, length: 12, camera: { motions: [] }, assets: [], settings: [], clips: [], rigs: { 'rig-1': chains }, layers: [{ ...layer, bones: bonesNow }], physics: { 'cut-1/bone-1-1': physics }, ...more };
  setState({ project: { id: 'p', name: 'p', scene } });
  return getState().project.scene;
};

test('a weight is one for all the tracks, or none is shown', () => {
  assert.equal(weightOfAll(put(bones()), physics), '1');
  assert.equal(weightOfAll(put(bones({ weight: '0.4' }, { weight: '0.4' })), physics), '0.4');
  assert.equal(weightOfAll(put(bones({ weight: '$wind' }, { weight: '$wind' })), physics), '$wind');
  assert.equal(weightOfAll(put(bones({ weight: '0.4' })), physics), null);
  assert.equal(weightOfAll(put(bones({}, {}, [{ kind: 'keys', property: 'track-1.weight', keys: [] }])), physics), null);
  assert.deepEqual(weighAll(put(bones()), physics, 0.5).map(e => [e.id, e.track, e.values.weight]), [['cut-1/bone-1-1', 'track-1', 0.5], ['cut-1/bone-1-2', 'track-2', 0.5]]);
  assert.deepEqual(weighAll(put(bones()), physics, 1).map(e => e.values.weight), [null, null]);
});

test('the chains beside it, and the next one turned on, hang as it does', () => {
  const s = put(bones());
  assert.deepEqual(physicsBesideEdits(layer, chains[1], physics).map(e => [e.do, e.id, e.values]), [['physicsSet', 'cut-1/bone-2-1', hangs]]);
  assert.deepEqual(nextNature(s, layer), hangs);
  assert.deepEqual(nextNature(put(bones(), { physics: {} }), layer), {});
  assert.equal(physicsOf(s, layer, chains[2]), undefined);
});

test('what does not come round is made key frames of the main timeline, once each; a clip is left', () => {
  const p = { ...physics, loose: [{ id: 'cut-1/rest-1', property: 'sway' }, { id: 'cut-1/rest-1', property: 'rotation' }, { id: 'cut-1', property: 'x' }] };
  assert.deepEqual(looseBakes(put(bones()), p).map(e => [e.do, e.id, e.property, e.add, e.clip]), [['bake', 'cut-1/rest-1', 'sway', true, undefined], ['bake', 'cut-1/rest-1', 'rotation', true, undefined]]);
});

test('every preset is told from the others, and undo calls each change what it is', () => {
  HANGS.forEach(([, v], i) => assert.equal(strengthAt(HANGS, name => String(v[name])), i));
  put(bones());
  const says = e => stepOf('projectEdit', { edits: [e] }), id = 'cut-1/bone-1-1';
  const all = [says({ do: 'physicsSet', id, values: { gravity: 1 } }), says({ do: 'physicsSet', id, values: {} }), says({ do: 'physicsSet', id: 'cut-1/bone-2-1', values: {} }), says({ do: 'physicsRemove', id }), says({ do: 'physicsRemove', id, keep: true })];
  assert.equal(new Set(all).size, 5);
  for (const s of all) assert.match(s, /bone-[12]/);
});
