// The closing eyes of a layer's picture (src/editor/eyeslids.ts): what the native side is asked to make, when a slider
// makes them anew, what the stage shows meanwhile, and what each step is called.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser, and a native side that answers when it is told to.
const sent = [];
let hear = () => {};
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
  chrome: { webview: { postMessage: m => sent.push(m), addEventListener: (_, f) => { hear = f; } } },
});
const { t } = await import('../src/i18n.ts');
const { setState } = await import('../src/store.ts');
const { stepOf } = await import('../src/editor/steps.ts');
const lids = await import('../src/editor/eyeslids.ts');

const layer = { id: 'cut-1', kind: 'layer', name: 'Figure', named: true, attributes: { source: 'image-1' }, mask: '', effects: [], motions: [] };
const made = { closed: 0.85, thickness: 0.7, curve: 0, strands: true, whole: false, group: 'eyes-1', old: false, repaired: false };
const show = of => setState({
  project: { id: 'p', name: 'p', scene: { name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [{ id: 'image-1', kind: 'image', width: 1000, height: 500 }], settings: [], clips: [], layers: [layer], eyes: {}, lids: of ? { 'cut-1': of } : {} } },
});
const makes = () => sent.filter(m => m.op === 'projectEyesMake');
const answer = (ok = true) => hear({ data: { type: 'projectAnswer', op: 'projectEyesMake', seq: makes().at(-1).seq, ok, made: [], why: '' } });

test('before there are closing eyes a slider only says what they will be made with', async () => {
  show(null);
  lids.setStyle('cut-1', { closed: 0.5 });
  assert.equal(makes().length, 0);
  assert.equal(lids.styleOf('cut-1').closed, 0.5);
  const done = lids.makeLids('cut-1');
  assert.equal(makes().length, 1);
  assert.deepEqual(makes()[0].style, { ...lids.USUAL_STYLE, closed: 0.5 });
  // One at a time.
  assert.ok(lids.makingLids());
  assert.equal(await lids.makeLids('cut-1'), false);
  assert.equal(makes().length, 1);
  answer();
  assert.equal(await done, true);
  assert.ok(!lids.makingLids());
});

test('afterwards it makes them anew when it is let go of, and only if it says something else', async () => {
  show(made);
  const before = makes().length;
  lids.tryStyle('cut-1', { curve: 0.4 });
  assert.equal(lids.styleOf('cut-1').curve, 0.4);
  assert.equal(makes().length, before);
  lids.setStyle('cut-1', { curve: 0 });
  assert.equal(makes().length, before);
  assert.equal(lids.styleOf('cut-1').curve, 0);
  lids.setStyle('cut-1', { thickness: 1 });
  assert.equal(makes().length, before + 1);
  assert.equal(makes().at(-1).style.thickness, 1);
  answer(false);
  await new Promise(done => setTimeout(done, 5));
  // Refused, they are as the project has them.
  assert.equal(lids.styleOf('cut-1').thickness, 0.7);
});

test('the eyes are held closed for as long as they are worked on', () => {
  assert.equal(lids.shutAt(), null);
  lids.shutEyes(0.5);
  assert.equal(lids.shutAt(), 0.5);
  lids.setRepairBrush({ on: true });
  assert.equal(lids.shutAt(), 1);
  lids.setRepairBrush({ from: [0.2, 0.3] });
  lids.leaveLids();
  assert.equal(lids.shutAt(), null);
  assert.ok(!lids.repairBrush().on && lids.repairBrush().from === null);
});

test('an eye less than eight pixels high is not taken apart', () => {
  const eye = y => ({ box: [0, 0, 1, 1], corners: [[0.4, 0.5], [0.5, 0.5]], upper: [], lash: [[0.42, 0.5], [0.45, 0.5], [0.48, 0.5]], lower: [[0.42, 0.5], [0.45, y], [0.48, 0.5]] });
  show(null);
  assert.ok(lids.tooSmall(layer, [eye(0.514)]));
  assert.ok(!lids.tooSmall(layer, [eye(0.518)]));
  assert.ok(lids.tooSmall(layer, [eye(0.6), eye(0.514)]));
});

test('each step says what it does', () => {
  show(null);
  assert.equal(stepOf('projectEyesMake', { layer: 'cut-1' }), t('step.eyes_make', { name: 'Figure' }));
  show(made);
  assert.equal(stepOf('projectEyesMake', { layer: 'cut-1' }), t('step.eyes_remake', { name: 'Figure' }));
  assert.equal(stepOf('projectEyesMake', { layer: 'cut-1', stroke: {} }), t('step.eyes_repair', { name: 'Figure' }));
  assert.equal(stepOf('projectEyesMake', { layer: 'cut-1', clear: true }), t('step.eyes_repair_clear', { name: 'Figure' }));
});
