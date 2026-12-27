// What the Editor's undo and redo call a step (src/editor/steps.ts): a component moved with the arrow keys, on the stage
// or by its offsets is moved, as a layer is, and changed otherwise.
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
const { t } = await import('../src/i18n.ts');
const { addComponent, moveAddedUnder, setState } = await import('../src/store.ts');
const { placing, stepOf } = await import('../src/editor/steps.ts');

const layer = { id: 'cut-1', kind: 'layer', name: 'Figure', named: true, attributes: {}, mask: '', effects: [], motions: [] };
setState({
  project: { id: 'p', name: 'p', scene: { name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [], settings: [], clips: [], layers: [layer] } },
  open: { instances: [{ id: 'clock', label: 'Clock' }] },
});

test('where a component is, and that alone, is placing it', () => {
  assert.ok(placing(['p1.offset-x', 'p1.offset-y']));
  assert.ok(placing(['p2.offset-y']));
  assert.ok(placing(['p1.offset-x', 'p1.anchor']));
  assert.ok(placing(['p1.anchor', 'p1.offset-x', 'p1.offset-y', 'p1.pin']));
  assert.ok(!placing(['p1.anchor']));
  assert.ok(!placing(['p1.offset-x', 'p1.size']));
  assert.ok(!placing(['color']));
  assert.ok(!placing([]));
});

test('a component nudged or dragged is moved, as a layer is', () => {
  const moved = t('step.move', { name: 'Clock' });
  assert.equal(stepOf('setMany', { instance: 'clock', values: { 'p1.offset-x': '1.2', 'p1.offset-y': '-3' } }), moved);
  assert.equal(stepOf('set', { instance: 'clock', key: 'p1.offset-y', value: '4' }), moved);
  assert.equal(stepOf('projectEdit', { edits: [{ do: 'drag', ids: ['cut-1'], from: [0, 0], to: [0.1, 0] }] }), t('step.move', { name: 'Figure' }));
  // Anything else is a change.
  assert.equal(stepOf('setMany', { instance: 'clock', values: { 'p1.offset-x': '1', 'p1.size': '20' } }), t('step.change', { name: 'Clock' }));
  assert.equal(stepOf('set', { instance: 'clock', key: 'color', value: '#fff' }), t('step.change', { name: 'Clock' }));
  assert.equal(stepOf('clear', { instance: 'clock', keys: ['p1.offset-x'] }), t('step.change', { name: 'Clock' }));
});

test('a component added under every layer and then moved is one step with its adding', () => {
  setState({ addUnder: true });
  posted.length = 0;
  addComponent('clock');
  const add = posted.find(m => m.op === 'add');
  assert.equal(add.to, 0);
  assert.ok(add.gesture > 0);
  moveAddedUnder('clock-2', { x: 0.3, y: 0.6 });
  const move = posted.find(m => m.op === 'setMany');
  // In the adding's gesture, set at once rather than as a drag still under way, which would be a step of its own.
  assert.equal(move.gesture, add.gesture);
  assert.ok(!move.live);
  assert.deepEqual(move.values, { 'p1.anchor': 'center', 'p1.offset-x': '-20', 'p1.offset-y': '10' });
  // Added on top, it is a gesture of no one's.
  setState({ addUnder: false });
  posted.length = 0;
  addComponent('clock');
  assert.equal(posted.find(m => m.op === 'add').gesture, undefined);
});

test("a change of how an effect's value is bound is the effect's, whether it is exposed or follows data", () => {
  const glow = { id: 'glow-1', type: 'glow', name: 'Milky way', params: {}, mask: '' };
  const ground = { ...layer, id: 'ground', name: 'Background', effects: [glow], motions: [{ kind: 'wave', property: 'glow-1.strength', amplitude: 0.1, period: 5 }] };
  setState({ project: { id: 'p', name: 'p', scene: { name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [], settings: [], clips: [], layers: [ground] } } });
  const named = stepOf('projectEdit', { edits: [{ do: 'setting', kind: 'number', on: 'glow-1', name: 'range', label: 'x', default: '1' }] });
  assert.equal(stepOf('projectEdit', { edits: [{ do: 'motionAdd', id: 'ground', motion: { kind: 'drive', property: 'glow-1.strength', by: 'clock.day' } }] }), named);
  assert.equal(stepOf('projectEdit', { edits: [{ do: 'motionRemove', id: 'ground', at: 0 }] }), named);
  assert.equal(stepOf('projectEdit', { edits: [{ do: 'motionSet', id: 'ground', at: 0, motion: { kind: 'wave', property: 'glow-1.strength', period: 6 } }] }), named);
  // The layer's own value stays the layer's.
  assert.equal(stepOf('projectEdit', { edits: [{ do: 'motionAdd', id: 'ground', motion: { kind: 'wave', property: 'opacity' } }] }), t('step.change', { name: 'Background' }));
});
