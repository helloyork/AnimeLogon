// Clips on the timeline: where their runs are, which the renderer is held to by the same table (tests/clipruns.h); the
// edits that make them, fill them and delete them (src/editor/clips.ts); the one open and its playhead (clipview.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import runs from '../../../tests/clipruns.h';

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
  chrome: { webview: { postMessage() {}, addEventListener() {} } },
});
const { setState } = await import('../src/store.ts');
const { clipRun, passesIn, alongOf, isInput, valueAt } = await import('../src/editor/sheet.ts');
const { clipFor, deleteClip, makeClip, moveInto, putInto, repeatOf, restsOf, restsText } = await import('../src/editor/clips.ts');
const view = await import('../src/editor/clipview.ts');
const { firstKey, keyedAt, keyedValue, keying, keysHere, newEase, setAutoKey } = await import('../src/editor/keying.ts');
const { playStage, seekStage, stageTime } = await import('../src/editor/stageclock.ts');
const { tracksOf } = await import('../src/editor/tracks.ts');

const keys = (property, at, values, more = {}) => ({ kind: 'keys', property, keys: at.map((a, i) => ({ at: String(a), value: String(values[i]), ease: 'linear' })), ...more });
const layer = (id, motions) => ({ id, kind: 'layer', name: id, named: true, attributes: {}, mask: '', effects: [], motions });
const sceneOf = (clips, ...layers) => ({ name: 's', width: 1920, height: 1080, length: 12, still: 0, clips, camera: { motions: [] }, assets: [], settings: [], layers, chosen: null, clicks: null });
const show = s => setState({ project: { id: 'p', name: 'p', scene: s }, open: { instances: [], wakeSeconds: 2 } });
const at = (s, id, property = 'x') => tracksOf(s).find(t => t.ref.id === id && t.ref.property === property);
// What the native side makes of the edits that put tracks in clips and move keys, for what they come to on the scene.
function after(s, edits) {
  const out = structuredClone(s), before = structuredClone(s);
  for (const e of edits) {
    if (e.do === 'clipAdd') out.clips.push({ id: 'clip-9', name: '', ...e.values });
    if (e.do === 'clipRemove') out.clips = out.clips.filter(c => c.id !== e.clip);
    if (e.do === 'trackClip') {
      const m = at(out, e.id, e.property).motion;
      if (e.clip) m.clip = e.clip;
      else delete m.clip;
      assert.equal(e.fit, false);
    }
    if (e.do === 'keysMove')
      for (const k of e.keys) at(out, k.id, k.property).motion.keys = at(before, k.id, k.property).motion.keys.map(x => ({ ...x, at: String(+(e.pivot + (+x.at - e.pivot) * e.scale + e.shift).toFixed(4)) }));
  }
  return out;
}

test('runs are where the renderer has them', () => {
  const table = JSON.parse(/R"\(([\s\S]*)\)"/.exec(runs)[1]);
  assert.ok(table.length >= 8);
  for (const { starts, ...c } of table) {
    const got = passesIn(clipRun({ ...c, name: '' }), 0, 60).filter(p => !p.back && p.start <= 60).map(p => p.start);
    assert.equal(got.length, starts.length, c.id);
    got.forEach((x, i) => assert.ok(Math.abs(x - starts[i]) < 1e-5, `${c.id} ${x} ${starts[i]}`));
  }
});

test('a clip made of tracks on the main timeline leaves what they do as it was', () => {
  const s = sceneOf([], layer('a', [keys('x', [3, 3.2, 3.5], [0, 10, 0])]), layer('b', [keys('y', [3.1, 3.4], [5, 5])]));
  const tracks = tracksOf(s);
  assert.deepEqual(clipFor(tracks, s), { id: '', name: '', length: '0.5', delay: '3', gap: '11.5' });
  const t = after(s, makeClip(tracks, 'clip-9', s));
  for (let u = 0; u < 30; u += 0.05) for (const [id, p] of [['a', 'x'], ['b', 'y']]) assert.ok(Math.abs(+valueAt(at(t, id, p), t, u) - +valueAt(at(s, id, p), s, u)) < 0.02, `${id} ${u}`);
  // Keys that end elsewhere than they began hold there until the main timeline comes round: they keep its length.
  const on = sceneOf([], layer('a', [keys('x', [3, 5], [0, 10])])), clip = clipFor(tracksOf(on), on), o = after(on, makeClip(tracksOf(on), 'clip-9', on));
  assert.deepEqual(clip, { id: '', name: '', length: '12' });
  for (let u = 0; u < 30; u += 0.07) assert.ok(Math.abs(+valueAt(at(o, 'a'), o, u) - +valueAt(at(on, 'a'), on, u)) < 0.02, `${u}`);
  assert.deepEqual(clipFor([], s), { id: '', name: '', length: '1' });
});

test('tracks put in a clip and taken out keep the moments of its first run', () => {
  const clips = [{ id: 'clip-1', name: '', length: '2', delay: '4', gap: '3-5' }], start = passesIn(clipRun(clips[0]), 0, 60)[0].start;
  const s = sceneOf(clips, layer('a', [keys('x', [5, 5.5], [0, 10])]), layer('b', [keys('x', [0, 1], [0, 10], { clip: 'clip-1' })]), layer('c', [keys('x', [0, 10], [0, 10])]));
  const into = after(s, moveInto([at(s, 'a')], 'clip-1', s));
  at(into, 'a').motion.keys.forEach((k, i) => assert.ok(Math.abs(+k.at + start - [5, 5.5][i]) < 1e-3));
  // Longer than the run: closer together, from its start.
  assert.deepEqual(at(after(s, moveInto([at(s, 'c')], 'clip-1', s)), 'c').motion.keys.map(k => +k.at), [0, 2]);
  const out = after(s, deleteClip('clip-1', s));
  assert.ok(!out.clips.length && !at(out, 'b').motion.clip);
  at(out, 'b').motion.keys.forEach((k, i) => assert.ok(Math.abs(+k.at - start - i) < 1e-3));
  assert.deepEqual(moveInto([at(s, 'b')], 'clip-1', s), []);
  // To and from an input, spread over it.
  assert.deepEqual(putInto([at(s, 'a')], 'day', clipRun({ id: 'day', name: '', by: 'clock.day' }), s).map(e => [e.do, e.fit]), [['trackClip', true]]);
});

// Keys of the same value with a stretch between them that rises and comes back, by its handles.
const bulge = (at, more = {}) => ({ kind: 'keys', property: 'x', keys: [{ at: String(at[0]), value: '5', ease: 'bezier', handles: '0.2 80 0.7 40' }, { at: String(at[1]), value: '5' }], ...more });
test('handles go into a clip and out of it as they are', () => {
  const s = sceneOf([], layer('a', [bulge([3, 5])])), was = u => +valueAt(at(s, 'a'), s, u), t = after(s, makeClip(tracksOf(s), 'clip-9', s));
  assert.equal(t.clips[0].length, '2');
  assert.ok(was(4) > 40);
  for (let u = 0; u < 30; u += 0.07) assert.ok(Math.abs(+valueAt(at(t, 'a'), t, u) - was(u)) < 0.05, `${u}`);
  const back = after(t, deleteClip('clip-9', t));
  for (let u = 0; u < 12; u += 0.07) assert.ok(Math.abs(+valueAt(at(back, 'a'), back, u) - was(u)) < 0.05, `${u}`);
});
test('a key put into a stretch with handles says no ease, so that it is cut where it is', () => {
  const s = sceneOf([{ id: 'clip-1', name: '', length: '2' }, { id: 'clip-2', name: '', by: 'clock.day' }], layer('a', [bulge([0, 2], { clip: 'clip-1' })]), layer('b', [bulge([0, 1], { clip: 'clip-2' })]), layer('c', [keys('x', [0, 2], [0, 10], { clip: 'clip-1' })]));
  const [a, b, c] = ['a', 'b', 'c'].map(id => at(s, id));
  assert.deepEqual([newEase(a, s, 1), newEase(c, s, 1), newEase(a, s, 2.5)], [{}, { ease: 'auto' }, { ease: 'auto' }]);
  show(s);
  view.followScene(s);
  view.openClip('clip-1');
  view.seekHead(0.5);
  const [k, l] = keysHere([a.ref, c.ref], s);
  assert.ok(k.at === 0.5 && !('ease' in k) && +k.value > 30 && l.ease === 'auto');
  view.openClip('clip-2');
  view.seekHead(0.5);
  setAutoKey(true);
  assert.deepEqual(keyedValue(b.ref, 7), [{ do: 'keySet', id: 'b', property: 'x', at: 0.5, value: 7 }]);
  setAutoKey(false);
  view.leaveClip();
});

test('how a clip comes round, as it is written', () => {
  const c = more => ({ id: 'c', name: '', length: '1', ...more });
  assert.deepEqual(restsOf(c({ gap: '2-5' })), { min: 2, max: 5 });
  assert.equal(restsText({ min: 2, max: 5 }), '2-5');
  assert.equal(restsText({ min: 3, max: 3 }), '3');
  assert.equal(restsText({ min: 0, max: 0 }), null);
  assert.equal(repeatOf(c({})), 'loop');
  assert.equal(repeatOf(c({ repeat: 'once' })), 'once');
  assert.equal(repeatOf(c({ repeat: 'once', gap: '2' })), 'loop');
  assert.equal(repeatOf(c({ repeat: 'bounce', gap: '2' })), 'bounce');
});

test('a clip of seconds open keeps the clock in one of its runs, and gives the moment back', () => {
  const s = sceneOf([{ id: 'clip-1', name: '', length: '0.5', gap: '2-4' }], layer('a', [keys('x', [0, 0.5], [0, 10], { clip: 'clip-1' })]));
  show(s);
  view.followScene(s);
  seekStage(1);
  const starts = passesIn(clipRun(s.clips[0]), 0, 60).map(p => p.start);
  view.openClip('clip-1', 2);
  assert.equal(view.openedClip(), 'clip-1');
  assert.ok(Math.abs(stageTime() - starts[2]) < 1e-3);
  view.seekHead(0.25);
  assert.ok(Math.abs(stageTime() - starts[2] - 0.25) < 1e-4 && Math.abs(view.headNow() - 0.25) < 1e-4);
  assert.equal(view.stageAsks(), '');
  // Past its end it stays on it; the last frame is still the run's.
  view.seekHead(3);
  assert.ok(view.headNow() > 0.4999 && +valueAt(at(s, 'a'), s, stageTime()) > 9.9);
  view.headToStart();
  assert.ok(view.headNow() < 1e-3 && stageTime() >= starts[2]);
  // A change of its length keeps the playhead's time in it.
  view.seekHead(0.25);
  const longer = { ...s, clips: [{ ...s.clips[0], length: '1' }] };
  show(longer);
  view.followScene(longer);
  assert.ok(Math.abs(view.headNow() - 0.25) < 1e-3);
  view.leaveClip();
  assert.equal(view.openedClip(), '');
  // Gone from the scene, it is left.
  view.openClip('clip-1');
  const none = sceneOf([], layer('a', []));
  show(none);
  view.followScene(none);
  assert.equal(view.openedClip(), '');
});

test('a clip along an input holds it on the stage alone, until it is left', async () => {
  const s = sceneOf([{ id: 'clip-1', name: '', by: 'clock.day' }, { id: 'clip-2', name: '', by: 'wake' }], layer('a', [keys('x', [0, 1], [0, 10], { clip: 'clip-1' })]));
  show(s);
  view.followScene(s);
  playStage(false);
  seekStage(1);
  view.openClip('clip-1');
  view.seekHead(0.75);
  assert.equal(view.stageAsks(), '&in=clock.day:0.750000');
  assert.equal(stageTime(), 1);
  assert.equal(view.inputHeld('clock.day'), 0.75);
  assert.equal(view.inputHeld('wake'), null);
  assert.equal(view.headText(0.75), '18:00');
  assert.equal(view.readHead('6:30'), +(6.5 / 24).toFixed(4));
  assert.equal(view.readHead('25:00'), null);
  view.stepHead(1);
  assert.equal(view.headText(view.headNow()), '18:05');
  view.openClip('clip-2');
  view.seekHead(0.4);
  assert.equal(view.stageAsks(), '&in=wake:0.400000');
  assert.equal(view.headText(0.4), '40%');
  assert.equal(view.readHead('25%'), 0.25);
  view.playHead(true);
  await new Promise(ok => setTimeout(ok, 120));
  assert.ok(view.headNow() > 0.42 && !view.headHeld());
  view.playHead(false);
  view.leaveClip();
  assert.equal(view.stageAsks(), '');
  assert.equal(view.inputHeld('wake'), null);
  assert.ok(isInput(alongOf(at(s, 'a'), s)));
});

test('a property\'s first key with a clip open goes in the clip', () => {
  const s = sceneOf([{ id: 'clip-1', name: '', length: '2' }, { id: 'clip-2', name: '', by: 'wake' }], layer('a', []));
  show(s);
  view.followScene(s);
  const ref = { id: 'a', property: 'x' };
  view.openClip('clip-1');
  view.seekHead(0.5);
  assert.deepEqual(firstKey(ref, s, 7).map(e => e.do), ['keySet', 'trackClip', 'keySet', 'keyRemove']);
  assert.equal(firstKey(ref, s, 7)[2].at, 0.5);
  view.seekHead(0);
  assert.deepEqual(firstKey(ref, s, 7).map(e => e.do), ['keySet', 'trackClip']);
  view.openClip('clip-2');
  view.seekHead(0.3);
  if (!keying().auto) setAutoKey(true);
  assert.deepEqual(keyedAt().along, { by: 'wake', at: 0.3 });
  view.leaveClip();
  assert.equal(keyedAt().along, undefined);
});
