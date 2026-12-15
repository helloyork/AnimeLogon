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
const points = await import('../src/editor/eyespointer.ts');

const layer = { id: 'cut-1', kind: 'layer', name: 'Figure', named: true, attributes: { source: 'image-1' }, mask: '', effects: [], motions: [] };
const made = { closed: 0.85, thickness: 0.7, curve: 0, strands: true, gaze: false, reach: 1, whole: false, group: 'eyes-1', old: false, repaired: false };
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

const eye = { box: [0.1, 0.2, 0.4, 0.5], corners: [[0.12, 0.3], [0.38, 0.31]], upper: [[0.18, 0.24], [0.25, 0.22], [0.32, 0.25]], lash: [[0.18, 0.28], [0.25, 0.26], [0.32, 0.29]], lower: [[0.18, 0.4], [0.25, 0.42], [0.32, 0.4]] };
const iris = [[0.25, 0.34], [0.3, 0.35], [0.24, 0.42]];
const showEyes = (eyes, of) => setState({
  project: { id: 'p', name: 'p', scene: { name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [{ id: 'image-1', kind: 'image', width: 1000, height: 500 }], settings: [], clips: [], layers: [layer], eyes: { 'cut-1': eyes }, lids: of ? { 'cut-1': of } : {} } },
});
const last = op => sent.filter(m => m.op === op).at(-1);

test('eyes that are to look about have their irises looked for, to be put right before they are made', async () => {
  showEyes([eye], null);
  assert.ok(!points.irisesOf('cut-1'));
  lids.setGaze('cut-1', true);
  assert.ok(points.irisesOf('cut-1'));
  const asked = last('projectEyes');
  assert.deepEqual([asked.layer, asked.irises], ['cut-1', true]);
  hear({ data: { type: 'projectEyes', seq: asked.seq, why: '', eyes: [{ ...eye, iris }] } });
  await new Promise(done => setTimeout(done, 5));
  assert.deepEqual(last('projectEdit').edits, [{ do: 'eyesSet', id: 'cut-1', eyes: [{ ...eye, iris }] }]);
  hear({ data: { type: 'projectAnswer', op: 'projectEdit', seq: last('projectEdit').seq, ok: true, made: [], why: '' } });
  // With closing eyes there, making them again finds what is missing; as shapes of the layer's own mesh they do not look about.
  showEyes([eye], made);
  lids.leaveLids();
  const before = makes().length;
  lids.setGaze('cut-1', true);
  assert.equal(makes().length, before + 1);
  assert.deepEqual([makes().at(-1).style.gaze, makes().at(-1).style.reach], [true, 1]);
  answer();
  await new Promise(done => setTimeout(done, 5));
  showEyes([eye], { ...made, gaze: true, whole: true });
  assert.ok(!points.irisesOf('cut-1'));
});

test('an iris goes by its middle, and by an end of an axis turns and grows about it', () => {
  const e = { ...eye, iris }, at = n => points.placeOf(e, { eye: 0, line: 'iris', at: n });
  assert.deepEqual(points.markOf('eye 1 iris 3'), { eye: 1, line: 'iris', at: 3 });
  assert.deepEqual(at(0), iris[0]);
  assert.deepEqual(at(3).map(v => +v.toFixed(5)), [0.2, 0.33]);
  const round = points.irisRound(iris, 4).map(p => p.map(v => +v.toFixed(5)));
  assert.deepEqual(round, [[0.3, 0.35], [0.24, 0.42], [0.2, 0.33], [0.26, 0.26]]);
  const put = (n, to) => points.movedEyes([e], { eye: 0, line: 'iris', at: n }, to)[0].iris;
  assert.deepEqual(put(0, [0.26, 0.35]), [[0.26, 0.35], [0.31, 0.36], [0.25, 0.43]]);
  assert.deepEqual(put(1, [0.32, 0.34]), [iris[0], [0.32, 0.34], iris[2]]);
  assert.deepEqual(put(4, [0.25, 0.27]), [iris[0], iris[1], [0.25, 0.41]]);
});

test('where the eyes look is shown for as long as they are worked on', () => {
  assert.equal(lids.lookAt(), null);
  lids.lookTo([1, 0.5]);
  assert.deepEqual(lids.lookAt(), [1, 0.5]);
  lids.lookStraight(true);
  assert.deepEqual(lids.lookAt(), [0.5, 0.5]);
  lids.lookStraight(false);
  lids.leaveLids();
  assert.equal(lids.lookAt(), null);
});

test('the mesh is out of the way of the eyes, however their tool is come to', async () => {
  const { boneTool, setBoneMode, setBoneTool, setShapeTool } = await import('../src/editor/bonetool.ts');
  show();
  setBoneTool({ on: true, mode: 'adjust', mesh: false, shaping: 'push' });
  setBoneMode('shapes');
  assert.ok(boneTool().mesh);
  setShapeTool('eyes');
  assert.ok(!boneTool().mesh);
  // Shown by its switch it stays, until another mode is taken; back from that the tool is still the eyes'.
  setBoneTool({ mesh: true });
  setShapeTool('eyes');
  assert.ok(boneTool().mesh);
  for (const mode of ['adjust', 'mesh', 'weights']) {
    setBoneMode(mode);
    setBoneMode('shapes');
    assert.equal(boneTool().shaping, 'eyes');
    assert.ok(!boneTool().mesh, mode);
  }
  setBoneMode('mesh');
  assert.ok(boneTool().mesh);
  setBoneTool({ on: false, mode: 'adjust', mesh: false, shaping: 'push' });
});
