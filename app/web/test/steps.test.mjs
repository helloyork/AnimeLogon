// What the Editor's undo and redo call a step (src/editor/steps.ts): a component moved with the arrow keys, on the stage
// or by its offsets is moved, as a layer is, and changed otherwise.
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
  chrome: { webview: { postMessage() {}, addEventListener() {} } },
});
const { t } = await import('../src/i18n.ts');
const { setState } = await import('../src/store.ts');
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
