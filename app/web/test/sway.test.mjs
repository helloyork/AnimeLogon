// "Apply to sibling bones" (src/editor/rig.ts swayBesideEdits): the siblings sway as the chosen strand does, with what
// moves its values, and each keeps its own phase and seed.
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
const { setState } = await import('../src/store.ts');
const { swayBesideEdits, swayBesideStep } = await import('../src/editor/rig.ts');
const { tn } = await import('../src/i18n.ts');
const { send } = await import('../src/native.ts');
await import('../src/editor/steps.ts');

const chain = (id, x) => ({ id, name: id, named: false, stiff: false, on: 'rest', bone: 0, joints: [[x, 0.1], [x, 0.5], [x, 0.9]] });
const sway = (values, more = {}) => ({ values: Object.fromEntries(Object.entries(values).map(([k, v]) => ['sway.' + k, String(v)])), sways: true, motions: [], ...more });
const bass = { kind: 'drive', property: 'sway.strength', by: 'audio.bass', from: '6', to: '18' };
const layer = {
  id: 'cut-1', kind: 'layer', name: 'Figure', named: true, attributes: { rig: 'rig-1' }, mask: '', effects: [], motions: [],
  bones: [
    { id: 'rest-1', values: {}, sways: false, motions: [] },
    { id: 'bone-1-1', ...sway({ strength: 12, period: 12, swings: 3, lag: 0.35, irregularity: 0.35, phase: 0, seed: 0 }) },
    { id: 'bone-2-1', ...sway({ strength: 6, period: 15, swings: 3, lag: 0.5, irregularity: 0.2, lean: 4, phase: 0.13, seed: 1 }, { motions: [bass] }) },
  ],
};
const rest = { id: 'rest', name: 'Torso', named: false, stiff: true, on: '', bone: 0, joints: [[0.5, 0], [0.5, 0.5], [0.5, 1]] };
const chains = [rest, chain('bone-1', 0.3), chain('bone-2', 0.6), chain('bone-3', 0.8)];
setState({ project: { id: 'p', name: 'p', scene: { name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [], settings: [], clips: [], rigs: { 'rig-1': chains }, layers: [layer] } } });

test('the siblings take the sway and what moves it, and keep their own phase and seed', () => {
  const edits = swayBesideEdits(layer, chains[2]);
  const of = id => edits.filter(e => e.id === `cut-1/${id}-1`);
  // A sibling that sways: its sway taken away and set again, as the other's but for its phase and seed.
  const one = of('bone-1');
  assert.deepEqual(one[0], { do: 'boneSet', id: 'cut-1/bone-1-1', values: { sway: null } });
  assert.deepEqual(one[1].values, { 'sway.strength': '6', 'sway.period': '15', 'sway.swings': '3', 'sway.lag': '0.5', 'sway.irregularity': '0.2', 'sway.lean': '4', 'sway.phase': '0', 'sway.seed': '0' });
  assert.deepEqual(one.slice(2), [{ do: 'motionAdd', id: 'cut-1/bone-1-1', motion: bass }]);
  // One that did not sway: the place the next strand would have.
  const three = of('bone-3');
  assert.equal(three[0].do, 'boneSet');
  assert.equal(three[0].values['sway.strength'], '6');
  assert.equal(three[0].values['sway.phase'], 0.26);
  assert.equal(three[0].values['sway.seed'], 2);
  // Nothing of its own, nor of the torso's.
  assert.equal(of('bone-2').length, 0);
  assert.equal(of('rest').length, 0);
});

test('undo calls it what it did, to how many, rather than a change of the first sibling', () => {
  const step = swayBesideStep(layer, chains[2]);
  assert.equal(step, tn('step.sway_beside', 2, { name: 'bone-1' }));
  assert.equal(swayBesideStep(layer, chains[1]), tn('step.sway_beside', 2, { name: 'bone-2' }));
  // A message that says what it is called is called that; one that does not is named from what it asks.
  posted.length = 0;
  const edits = swayBesideEdits(layer, chains[2]);
  send('projectEdit', { edits, step, seq: 1 });
  send('projectEdit', { edits, seq: 2 });
  assert.equal(posted[0].step, step);
  assert.ok(posted[1].step && posted[1].step !== step);
});
