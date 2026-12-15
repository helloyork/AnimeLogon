// Every animated track on the timeline: the rows of what moves without keys, searching them, loops kept smooth
// (src/editor/loops.ts, as sceneedit.cpp keeps them), keys of several tracks moved, scaled and aligned together
// (keydrag.ts), and what is dragged lands on (snapping.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser; what it sends is kept and answered.
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} }, sent = [], kept = new Map();
Object.assign(globalThis, {
  window: globalThis,
  addEventListener() {},
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '?window=editor', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: k => kept.get(k) ?? null, setItem: (k, v) => kept.set(k, v), removeItem: k => kept.delete(k) },
  requestAnimationFrame: f => setTimeout(f, 0),
  cancelAnimationFrame: clearTimeout,
  chrome: { webview: { postMessage: m => sent.push(m), addEventListener() {} } },
});
const { setState } = await import('../src/store.ts');
const { animated, foundRows, landed, lanesOf, scaleLeast, sheetRows, SWAY, trackKey } = await import('../src/editor/sheet.ts');
const { closingAt, isClosed, kept: keptKeys, lengthSet, loopOf, opened, plainKeys, seamed, setSmoothLoops } = await import('../src/editor/loops.ts');
const { movingEdits, otherKeys, partsOf, rangeOf } = await import('../src/editor/keydrag.ts');
const { setSnapping, snapAt, snapFrame } = await import('../src/editor/snapping.ts');
const { applied, drawnKeys, stillOf } = await import('../src/editor/curves.ts');
const { frameRate, onFrame, seekStage, setFrameRate } = await import('../src/editor/stageclock.ts');
const { tracksOf } = await import('../src/editor/tracks.ts');
const { keysHere, playheadIn } = await import('../src/editor/keying.ts');
const { leaveClip, openClip, seekHead } = await import('../src/editor/clipview.ts');
const { autosText } = await import('../src/editor/trackvalue.ts');

const keys = (property, list, more = {}) => ({ kind: 'keys', property, keys: list.map(([at, value, ease = 'auto', handles]) => ({ at: String(at), value: String(value), ease, ...(handles ? { handles } : {}) })), ...more });
const layer = (id, motions, more = {}) => ({ id, kind: 'layer', name: id, named: true, attributes: {}, mask: '', effects: [], motions, ...more });
const sceneOf = (layers, more = {}) => ({ name: 's', width: 1920, height: 1080, length: 12, still: 0, clips: [], camera: { motions: [] }, assets: [], settings: [], layers, chosen: null, clicks: null, ...more });
const names = { holder: id => id, property: (id, p) => p, effect: (id, e) => e, bone: (id, b) => b, track: (id, t) => t };
const show = s => { setState({ project: { id: 'p', name: 'p', scene: s }, open: { instances: [], wakeSeconds: 2 } }); return s; };
const track = (s, id, property) => tracksOf(s).find(t => t.ref.id === id && t.ref.property === property);
const picked = (...list) => new Map(list.map(([id, property, at]) => [trackKey({ id, property }), { ref: { id, property }, at }]));

const moving = sceneOf([
  layer('ground', [{ kind: 'wave', property: 'y', amount: '4', period: '8' }, keys('y', [[0, 0], [6, 10]])], { attributes: { full: 'true' } }),
  layer('hero', [{ kind: 'drive', property: 'scale', by: 'audio.bass', from: '1', to: '1.2' }, { kind: 'wander', property: 'rotation', amount: '2', period: '5' }, { kind: 'drive', property: 'opacity', by: '$show', from: '0', to: '1' }, keys('x', [[0, 5]])],
    { bones: [{ id: 'hair', values: {}, sways: true, motions: [] }, { id: 'arm', values: {}, sways: false, motions: [] }] }),
  layer('still', []),
], { camera: { motions: [{ kind: 'wave', property: 'x', amount: '3', period: '20' }] } });

test('what moves without keys has a track, beside its keys where it has both', () => {
  const lanes = lanesOf(moving).map(l => [l.ref.id, l.ref.property, !!l.track, l.autos.map(a => a.kind).join()]);
  assert.deepEqual(lanes, [
    ['ground', 'y', true, 'wave'], ['hero', 'scale', false, 'drive'], ['hero', 'rotation', false, 'wander'], ['hero', 'x', true, ''], ['hero/hair', SWAY, false, 'sway'], ['#camera', 'x', false, 'wave'],
  ]);
  // Every one of them is of a layer that the timeline lists; one that stands still is not.
  assert.deepEqual([...animated(moving)].sort(), ['#camera', 'ground', 'hero']);
  const rows = sheetRows(moving, animated(moving), new Set(), names);
  const scale = rows.find(r => r.kind === 'track' && r.ref?.property === 'scale');
  assert.deepEqual([scale.of, scale.autos.map(a => a.kind)], [[], ['drive']]);
  const y = rows.find(r => r.kind === 'track' && r.ref?.property === 'y');
  assert.deepEqual([y.of.length, y.autos.map(a => a.kind)], [1, ['wave']]);
  // A layer says that something under it moves by itself.
  assert.ok(rows.find(r => r.kind === 'holder' && r.holder === 'hero').auto);
});

test('keys along an input are no keys in time: a bar says what they follow, and the playhead is nowhere on them', () => {
  const day = more => keys('scale', [[0, 1], [0.3, 1.4], [1, 1.2]], { by: 'clock.day', ...more });
  const s = show(sceneOf([
    layer('hero', [day({}), { ...day({ add: 'true', id: 'track-1' }), property: 'x' }, keys('y', [[0, 5]], { clip: 'clip-1' }), { ...day({ by: '$show' }), property: 'opacity' }]),
  ], { clips: [{ id: 'clip-1', name: 'day', by: 'clock.day' }], settings: [{ id: 'show', kind: 'number', label: 'Show', default: '1', min: 0, max: 1 }] }));
  const rows = sheetRows(s, ['hero'], new Set(), names).filter(r => r.kind === 'track').map(r => [r.ref.property, r.ref.track ?? '', r.of.length, (r.autos ?? []).map(a => a.kind).join()]);
  // One that follows a setting is not on the timeline, as a drive by one is not; an additive track is under its value.
  assert.deepEqual(rows, [['scale', '', 0, 'keys'], ['x', '', 0, ''], ['x', 'track-1', 0, 'keys'], ['y', '', 1, '']]);
  assert.equal(autosText([{ kind: 'keys', motion: s.layers[0].motions[0] }], { id: 'hero', property: 'scale' }, s).split(' · ').at(-1), '1 – 1.4');
  // With a clip along the same input open, only that clip's are at its playhead, and only they take keys there.
  openClip('clip-1');
  seekHead(0.4);
  assert.equal(playheadIn(track(s, 'hero', 'y'), s), 0.4);
  assert.equal(playheadIn(track(s, 'hero', 'scale'), s), null);
  assert.deepEqual(keysHere([{ id: 'hero', property: 'scale' }, { id: 'hero', property: 'y' }], s).map(e => e.property), ['y']);
  leaveClip();
});

test('rows are found by their names, with what they are under', () => {
  const rows = sheetRows(moving, ['ground', 'hero'], new Set(), names), said = list => list.map(r => r.label);
  assert.deepEqual(said(foundRows(rows, 'ROT')), ['hero', 'rotation']);
  // A layer found comes with all of it.
  assert.deepEqual(said(foundRows(rows, 'ground')), ['ground', 'y']);
  assert.deepEqual(foundRows(rows, 'nothing'), []);
  assert.equal(foundRows(rows, '').length, rows.length);
});

const loop = { length: 12, rests: false }, key = (at, v, ease = 'auto') => ({ at, v: [v], ease, bezier: [] });
const round = [key(0, 0), key(4, 100), key(8, -100), key(12, 0)];
test('a loop goes through its end as steep as it comes in, in the numbers the native side writes', () => {
  const drawn = seamed(round, loop);
  // tests/scenekeys_tests.cpp SceneLoopsAreKeptSmooth has the same two.
  assert.deepEqual([drawn[0].handles, drawn[2].handles], [[0.33333, 33.33333, 0.66667, 0], [0.33333, 0, 0.66667, -33.33333]]);
  assert.deepEqual(opened(drawn, loop), round);
  // Shaped by hand it is left so; resting at its end, or there and back, there is nothing to go through.
  const byHand = round.map((k, i) => (i ? k : { ...k, ease: 'bezier', handles: [0.2, 10, 0.8, 0] }));
  assert.equal(opened(byHand, loop), byHand);
  assert.equal(seamed(round, { length: 12, rests: true }), round);
  assert.equal(seamed(round, null), round);
});

test('either end of a loop follows the other, and a second key brings the one at the end', () => {
  const at = ks => ks.map(k => `${k.at}=${k.v}`).join(' ');
  assert.equal(at(keptKeys([key(0, 5)], [key(0, 5), key(3, 9)], loop)), '0=5 3=9 12=5');
  assert.equal(at(keptKeys(round, [key(0, 20), ...round.slice(1)], loop)), '0=20 4=100 8=-100 12=20');
  assert.equal(at(keptKeys(round, [...round.slice(0, 3), key(12, 7)], loop)), '0=7 4=100 8=-100 12=7');
  // Taken away alone, it stays away; with a value of its own, it keeps that.
  assert.equal(at(keptKeys(round, round.slice(0, 3), loop)), '0=0 4=100 8=-100');
  assert.equal(at(keptKeys([key(0, 0)], [key(0, 0), key(12, 360)], loop)), '0=0 12=360');
  assert.ok(isClosed(round, loop) && !isClosed(round.slice(0, 3), loop) && !isClosed(round, null));
});

test('what goes round: the main timeline and clips that loop, not those played once or there and back', () => {
  const s = sceneOf([layer('a', ['loop', 'once', 'bounce'].map(r => keys(r, [[0, 0], [1, 1], [2, 0]], { clip: r })).concat(keys('x', [[0, 0], [12, 0]]))),
  ], { clips: ['loop', 'once', 'bounce'].map(r => ({ id: r, name: r, length: '2', repeat: r })) });
  assert.deepEqual(['loop', 'once', 'bounce', 'x'].map(p => loopOf(track(s, 'a', p), s)), [{ length: 2, rests: false }, null, null, { length: 12, rests: false }]);
});

const two = sceneOf([
  layer('a', [keys('x', [[0, 0], [3, 40], [7, -30], [12, 0]]), keys('opacity', [[1, 1], [4, 0.4]])]),
  layer('b', [keys('opacity', [[2, 1], [5, 0.2], [8, 0.9]])]),
]);
test('keys of several layers move and are scaled as one, each within its run, the end of a loop staying', () => {
  const s = show(two), sel = picked(['a', 'x', [3, 7, 12]], ['a', 'opacity', [1]], ['b', 'opacity', [5]]);
  assert.equal(closingAt(track(s, 'a', 'x'), s), 12);
  const { parts, still, room } = partsOf(sel, s, 1);
  assert.deepEqual([...parts].map(([k, p]) => [k, p.at, p.pivot]), [['a|x|', [3, 7], 1], ['a|opacity|', [1], 1], ['b|opacity|', [5], 1]]);
  assert.deepEqual([...still], [['a|x|', 12]]);
  // As far back as the first of them goes, as far on as the last does.
  assert.deepEqual([room.low, room.high], [-1, 5]);
  assert.deepEqual(rangeOf(sel, s), [1, 7]);
  assert.equal(rangeOf(picked(['a', 'x', [3]], ['b', 'opacity', [3]]), s), null);
  const [edit, ...more] = movingEdits({ parts, by: 0, times: 0.5 });
  assert.deepEqual([edit.do, edit.scale, edit.pivot, edit.keys.length, more.length], ['keysMove', 0.5, 1, 3, 0]);
  // The one at the end by itself is taken away from there: a copy stays.
  assert.deepEqual([...partsOf(picked(['a', 'x', [12]]), s).parts.values()].map(p => p.at), [[12]]);
  // What they land on: the other keys of the tracks listed.
  assert.deepEqual(otherKeys(s, [{ id: 'a', property: 'x' }, { id: 'b', property: 'opacity' }], parts, 0, 12), [0, 2, 8, 12]);
});
test('with loops left as they are, the key at the end is one like any other', () => {
  setSmoothLoops(false);
  const s = show(two);
  assert.deepEqual([...partsOf(picked(['a', 'x', [7, 12]]), s).parts.values()].map(p => p.at), [[7, 12]]);
  assert.equal(closingAt(track(s, 'a', 'x'), s), null);
  setSmoothLoops(true);
});
test('a shorter timeline that leaves the keys where they are takes the ends of its loops along', () => {
  const s = show(two);
  assert.deepEqual(lengthSet(s, null, 9, false).map(e => [e.do, e.id, e.at ?? e.length]), [['keyRemove', 'a', [12]], ['sceneLength', undefined, 9]]);
  assert.deepEqual(lengthSet(s, null, 9, true).map(e => e.do), ['sceneLength']);
  assert.deepEqual(lengthSet(s, null, 15, false).map(e => e.do), ['sceneLength']);
});

test('the curves draw a loop as it will be kept, while its keys are moved and scaled', () => {
  const s = show(two), curve = { id: 'x', keys: plainKeys(track(s, 'a', 'x'), s), length: 12, loop }, pick = new Map([['x', [0, 3, 12]]]);
  assert.deepEqual([...stillOf([curve], pick)], [['x', 12]]);
  const up = applied([curve], { kind: 'move', picked: pick, by: 0, dv: 5 }).after.get('x');
  assert.deepEqual(up.map(k => [k.at, k.v[0]]), [[0, 5], [3, 45], [7, -30], [12, 5]]);
  const half = applied([curve], { kind: 'move', picked: new Map([['x', [3, 7]]]), by: 0, dv: 0, scale: { times: 0.5, pivots: new Map([['x', 1]]) } }).after.get('x');
  assert.deepEqual(half.map(k => k.at), [0, 2, 4, 12]);
  assert.ok(drawnKeys(curve)[0].handles && !curve.keys[0].handles);
});

test('what is dragged lands on another key or the playhead near it, else on a frame of the rate chosen', () => {
  show(two);
  seekStage(5.51);
  const at = (t, o = {}) => { const r = snapAt(t, 100, [2, 4.02], o.free ?? false); return [+r.t.toFixed(4), r.on]; };
  assert.deepEqual(at(4.05), [4.02, 4.02]);
  assert.deepEqual(at(5.5), [5.51, 5.51]);
  assert.deepEqual(at(3.01), [3, null]);
  assert.deepEqual(at(4.05, { free: true }), [4.05, null]);
  setSnapping({ keys: false });
  assert.deepEqual(at(4.05), [+(Math.round(4.05 * 30) / 30).toFixed(4), null]);
  setSnapping({ keys: true, frames: false });
  assert.deepEqual(at(3.01), [3.01, null]);
  setSnapping({ frames: true, on: false });
  assert.deepEqual(at(4.05), [4.05, null]);
  setSnapping({ on: true });
  assert.equal(frameRate(), 30);
  setFrameRate(24);
  assert.deepEqual([onFrame(1.03), snapFrame(1.03, false), snapFrame(1.03, true)].map(n => +n.toFixed(5)), [+(25 / 24).toFixed(5), +(25 / 24).toFixed(5), 1.03]);
  setFrameRate(30);
  assert.deepEqual(landed(3, 0.1, []), { t: 3, on: null });
});

test('keys scaled together never come nearer than two keys of a track may lie', () => {
  const least = scaleLeast([{ at: [1, 2, 2.5] }, { at: [4] }]);
  assert.ok(least > 0 && least * 0.5 >= 0.001 - 1e-9 && least < 0.1);
});

const { closeLoops, keying, keysAt: momentOf, loopsBroken, loopsClosed, selectSheet } = await import('../src/editor/keying.ts');
test('a loop whose handles were broken apart is not called smooth, and closing it lines them up', () => {
  const ref = { id: 'a', property: 'x' };
  const of = list => show(sceneOf([layer('a', [keys('x', list)])]));
  assert.equal(loopsBroken([ref], of([[0, 5], [12, 5]])), false);
  assert.equal(loopsBroken([ref], of([[0, 5]])), false);
  assert.equal(loopsBroken([ref], of([[0, 5], [12, 9]])), true);
  const bent = of([[0, 5, 'bezier', '0.3 20 0.7 20'], [12, 5]]);
  assert.deepEqual([loopsBroken([ref], bent), loopsClosed([ref], bent)], [true, false]);
  sent.length = 0;
  closeLoops([ref], true);
  const { edits } = sent.at(-1), [e] = edits;
  assert.deepEqual([edits.length, e.do, e.at, e.ease], [1, 'keySet', 0, 'bezier']);
  const [, up, , down] = e.handles.split(' ').map(Number);
  assert.ok(up === 20 && down < 0);
  assert.equal(loopsBroken([ref], of([[0, 5, 'bezier', e.handles], [12, 5]])), false);
  // Straight stretches run on by themselves instead.
  of([[0, 5, 'linear'], [4, 9, 'linear'], [12, 5]]);
  closeLoops([ref], true);
  assert.deepEqual(sent.at(-1).edits.map(x => [x.at, x.ease]), [[0, 'auto'], [4, 'auto']]);
});

test('undo and redo select the keys that were selected then, where the step changed them', () => {
  const at = (moment, list, more = {}) => ({ id: 'p', moment, scene: sceneOf([layer('a', [keys('x', list)], more)]) });
  const sel = () => [...keying().selected.values()].flatMap(v => v.at);
  const one = at(1, [[0, 1], [2, 2], [4, 3]]), two = at(2, [[0, 1], [3, 2], [6, 3]]), gone = at(3, [[0, 1]]);
  selectSheet(picked(['a', 'x', [2, 4]]), [trackKey({ id: 'a', property: 'x' })]);
  momentOf(one, two);
  selectSheet(picked(['a', 'x', [3, 6]]));
  momentOf(two, gone);
  selectSheet(new Map());
  momentOf(gone, two);
  assert.deepEqual(sel(), [3, 6]);
  momentOf(two, one);
  assert.deepEqual([sel(), keying().picked.length], [[2, 4], 1]);
  momentOf(one, two);
  assert.deepEqual(sel(), [3, 6]);
  // A step about something else leaves what is selected now.
  const other = at(4, [[0, 1], [3, 2], [6, 3]], { attributes: { y: '4' } });
  momentOf(two, other);
  selectSheet(picked(['a', 'x', [0]]));
  momentOf(other, two);
  assert.deepEqual(sel(), [0]);
  // Of another project nothing is known.
  selectSheet(new Map());
  momentOf(two, { ...one, id: 'q' });
  assert.deepEqual(sel(), []);
});

const { autoText } = await import('../src/editor/trackvalue.ts');
const { followsData } = await import('../src/editor/keyframes.ts');
const { setLang } = await import('../src/i18n.ts');
test('a bar says its numbers as the fields that set them round them, and data names without spaces', () => {
  const s = show(sceneOf([])), wave = m => ({ kind: 'wave', motion: m });
  assert.match(autoText(wave({ kind: 'wave', property: 'x', amplitude: String(1920 * 0.01506), period: '12.04' }), { id: '#camera', property: 'x' }, s), / 12 .*±1\.5 /);
  assert.match(autoText(wave({ kind: 'wave', property: 'rotation', amplitude: '0.26', period: '9.96' }), { id: '', property: 'rotation' }, s), / 10 .*±0\.3°/);
  assert.equal(followsData('一天中的时间'), '随一天中的时间变化');
  assert.equal(followsData('CPU 占用率'), '随 CPU 占用率变化');
  setLang('ja');
  assert.equal(followsData('時刻'), '時刻に連動');
  assert.equal(followsData('CPU'), 'CPU に連動');
  setLang('en');
  assert.equal(followsData('time'), 'Follows time');
  setLang('zh-Hans');
});
