// The dope sheet's model (src/editor/sheet.ts): the renderer's numbers, where runs are, values between keys, rows,
// selections, copying.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import {
  alongOf, animated, clipSeed, copyKeys, hash, keepSelection, keysAt, localAt, mainRun, motionSeed, movedTo, passesIn, pasted, saltOf, selectKeys,
  beginsFolded, rowsOver, rulerView, scaleRoom, sheetRows, shiftRoom, shownFor, timeOf, trackKey, unit, valueAt, written, numbers,
} from '../src/editor/sheet.ts';
import { tracksOf } from '../src/editor/tracks.ts';

const keys = (property, at, values, more = {}) => ({ kind: 'keys', property, keys: at.map((a, i) => ({ at: String(a), value: String(values[i]), ease: more.ease ?? 'linear' })), ...more });
const layer = (id, motions, more = {}) => ({ id, kind: 'layer', name: id, named: true, attributes: {}, mask: '', effects: [], motions, ...more });
const scene = {
  name: 'S', width: 1920, height: 1080, length: 12, still: 3,
  clips: [{ id: 'blink', name: '', length: '0.5', gap: '2-4' }, { id: 'swing', name: 'Swing', length: '2', repeat: 'bounce' }],
  layers: [
    layer('ground', [], { attributes: { full: 'true' } }),
    layer('hero', [keys('y', [0, 6, 12], [100, 50, 100]), keys('glow-1.strength', [0, 2], [0, 1]), keys('opacity', [0, 0.5], [1, 0], { clip: 'blink' }), keys('x', [0], [5], { add: 'true', id: 'track-1' })],
      { effects: [{ id: 'glow-1', name: '', type: 'glow', mask: '', params: {} }], bones: [{ id: 'red-1', values: {}, sways: false, motions: [keys('rotation', [0, 2], [0, 30], { clip: 'swing' })] }] }),
    layer('group-1', [], { kind: 'group', layers: [layer('leaf', [keys('x', [0, 1], [0, 10], { duration: '1', gap: '1-3' })])] }),
  ],
  camera: { motions: [keys('scale', [0, 12], [1, 1.2])] },
  assets: [], settings: [{ id: 'tone', kind: 'number', label: 'Tone', default: '0.25' }], chosen: null, clicks: null,
};
const track = (id, property, extra) => tracksOf(scene).find(t => t.ref.id === id && t.ref.property === property && (t.ref.track ?? '') === (extra ?? ''));

test('the numbers are the renderer\'s (scenegraph.cpp Hash and Unit, from a build of it)', () => {
  assert.equal(hash(1, 2), 3836959040);
  assert.equal(hash(0xc11b5eed, 'b'.charCodeAt(0)), 26732890);
  assert.equal(hash(4000000000, 3999999999), 2065935280);
  const seed = clipSeed('clip-1', 7);
  assert.equal(seed, 1192085175);
  assert.equal(unit(seed, 0).toFixed(12), '0.106358785415');
  assert.equal(unit(seed, 5).toFixed(12), '0.609800683567');
  assert.equal(unit(seed, 123456).toFixed(12), '0.141326268669');
  assert.equal(saltOf('layer-2'), 4289207469);
  assert.equal(saltOf('layer-2/red-1'), 1821072763);
  assert.equal(saltOf('#camera'), 2196892588);
  assert.equal(saltOf(''), 2196892588);
});

test('a run is where the renderer has it, and its passes are where it is at its start', () => {
  const main = mainRun(12);
  assert.equal(localAt(main, 13.5), 1.5);
  const bounce = { length: 2, repeat: 'bounce', delay: 1, gapMin: 0, gapMax: 0, seed: 0 };
  assert.equal(localAt(bounce, 0.5), 0);
  assert.equal(localAt(bounce, 2), 1);
  assert.equal(localAt(bounce, 4), 1);
  const once = { length: 2, repeat: 'once', delay: 0, gapMin: 0, gapMax: 0, seed: 0 };
  assert.equal(localAt(once, 9), 2);
  assert.deepEqual(passesIn(once, 0, 20).map(p => p.start), [0]);
  // With rests: inside each pass the run is at its time since the pass began, between them at its start.
  const blink = alongOf(track('hero', 'opacity'), scene);
  assert.equal(blink.clip, 'blink');
  const passes = passesIn(blink, 0, 60);
  assert.ok(passes.length > 8 && passes.length < 30);
  for (const p of passes) {
    assert.ok(Math.abs(localAt(blink, p.start + 0.2) - 0.2) < 1e-9);
    assert.equal(localAt(blink, p.end + 0.01), 0);
    assert.equal(timeOf(p, 0.3), p.start + 0.3);
  }
  for (let i = 1; i < passes.length; i++) {
    const rest = passes[i].start - passes[i - 1].end;
    assert.ok(rest >= 2 - 1e-9 && rest <= 4 + 1e-9, `rest ${rest}`);
  }
  // A bounce's way back.
  const swing = passesIn(alongOf(track('hero/red-1', 'rotation'), scene), 0, 8);
  assert.deepEqual(swing.map(p => [p.start, p.back]), [[0, false], [2, true], [4, false], [6, true], [8, false]]);
  assert.equal(timeOf(swing[1], 0.5), 3.5);
  // Its own run takes its numbers from its layer and its property.
  const leaf = track('leaf', 'x');
  assert.equal(alongOf(leaf, scene).seed, motionSeed('leaf', scene.layers[2].layers[0].motions, 0));
});

test('values between keys are the renderer\'s: eases, automatic slopes, colours and settings', () => {
  const k = (at, v, ease = 'linear') => ({ at, v: [v], ease, bezier: [] });
  assert.deepEqual(keysAt([k(0, 0), k(2, 10)], 1), [5]);
  assert.deepEqual(keysAt([k(0, 0, 'step'), k(2, 10)], 1.9), [0]);
  assert.deepEqual(keysAt([k(0, 0, 'smooth'), k(2, 10)], 0.5), [1.5625]);
  assert.deepEqual(keysAt([k(0, 0), k(2, 10)], -1), [0]);
  assert.deepEqual(keysAt([k(0, 0), k(2, 10)], 5), [10]);
  // Automatic: flat at the ends, never past a key.
  const auto = [k(0, 0, 'auto'), k(1, 10, 'auto'), k(2, 12, 'auto'), k(3, 0, 'auto')];
  for (let t = 0; t <= 3; t += 0.05) { const [v] = keysAt(auto, t); assert.ok(v >= -1e-9 && v <= 12 + 1e-9); }
  assert.ok(Math.abs(keysAt(auto, 0.01)[0]) < 0.05);
  assert.equal(valueAt(track('hero', 'y'), scene, 3), '75');
  assert.equal(valueAt(track('hero', 'y'), scene, 15), '75');
  assert.deepEqual(numbers('$tone', scene), [0.25]);
  assert.equal(written(numbers('#FF8000'), '#000000'), '#FF8000');
  assert.equal(written([0.5, 0.5, 0.5, 1], '#000000'), '#808080');
});

test('rows: a layer, then its own tracks, each effect\'s and each bone\'s, folded where asked', () => {
  const names = { holder: id => `[${id}]`, property: (id, p) => `${id}:${p}`, effect: (l, e) => `fx ${e}`, bone: (l, b) => `bone ${b}`, track: (id, t) => t };
  const rows = sheetRows(scene, ['hero', '#camera'], new Set(), names);
  assert.deepEqual(rows.map(r => `${r.kind}/${r.depth}/${r.label}${r.added ? '+' : ''}`), [
    'holder/0/[hero]', 'track/1/hero:y', 'track/1/hero:opacity', 'track/1/hero:x', 'track/2/track-1+', 'part/1/fx glow-1', 'track/2/hero:glow-1.strength', 'part/1/bone red-1', 'track/2/hero/red-1:rotation',
    'holder/0/[#camera]', 'track/1/#camera:scale',
  ]);
  assert.equal(rows[0].of.length, 5);
  const folded = sheetRows(scene, ['hero'], new Set(['p:hero|glow-1', 'p:hero/red-1']), names);
  assert.deepEqual(folded.map(r => r.kind), ['holder', 'track', 'track', 'track', 'track', 'part', 'part']);
  assert.deepEqual(sheetRows(scene, ['hero'], new Set(['h:hero']), names).length, 1);
  // What has tracks, as the list shows it: the topmost first, the camera last; and what a selected group holds.
  assert.deepEqual(animated(scene), ['leaf', 'hero', '#camera']);
  assert.deepEqual(shownFor(scene, ['group-1']), ['group-1', 'leaf']);
  assert.deepEqual(shownFor(scene, ['ground']), ['ground']);
});

test('rows: bones as they hang from one another, with what sways a chain under the chain', () => {
  const chain = (id, n, on = '') => ({ id, name: id, named: false, stiff: true, on, bone: 0, joints: Array.from({ length: n + 1 }, (_, i) => [0, i]) });
  const bone = (id, ...motions) => ({ id, values: {}, sways: false, motions });
  const figure = layer('hero', [keys('y', [0], [1])], {
    attributes: { rig: 'rig-1' },
    bones: [
      bone('bone-2-1', keys('sway.strength', [0], [1])), bone('bone-2-3', keys('rotation', [0, 1], [0, 1]), keys('x', [0], [1])),
      bone('bone-3-1', keys('rotation', [2], [0])), bone('bone-9-1', keys('rotation', [0], [0])), bone('shape:lid', keys('weight', [0], [1])),
    ],
  });
  const s = { ...scene, layers: [figure], rigs: { 'rig-1': [chain('torso', 2), chain('bone-1', 2, 'torso'), chain('bone-2', 3, 'bone-1'), chain('bone-3', 1, 'bone-2'), chain('bone-4', 2)] } };
  const names = { holder: id => `[${id}]`, property: (id, p) => `${id}:${p}`, effect: (l, e) => e, bone: (l, b) => b, track: (id, t) => t };
  const rows = closed => sheetRows(s, ['hero'], new Set(closed), names).map(r => `${r.depth} ${r.kind} ${r.label} ${r.of.length}${r.bone ? ` ${r.bone.chain}/${r.bone.at}` : ''}`);
  // The chains that only lead to one with tracks show too; the only bone of a chain is the chain.
  assert.deepEqual(rows([]), [
    '0 holder [hero] 7', '1 track hero:y 1',
    '1 part torso 4 torso/0', '2 part bone-1 4 bone-1/0', '3 part bone-2 4 bone-2/0', '4 track hero/bone-2-1:sway.strength 1',
    '4 part bone-2-3 2 bone-2/2', '5 track hero/bone-2-3:rotation 1', '5 track hero/bone-2-3:x 1', '4 part bone-3 1 bone-3/0', '5 track hero/bone-3-1:rotation 1',
    '1 part bone-9-1 1', '2 track hero/bone-9-1:rotation 1', '1 part shape:lid 1', '2 track hero/shape:lid:weight 1',
  ]);
  // Folded, a chain still shows the keys of all that hangs from it.
  assert.deepEqual(rows(['c:hero/bone-1']).slice(2, 5), ['1 part torso 4 torso/0', '2 part bone-1 4 bone-1/0', '1 part bone-9-1 1']);
});

test('rows: what the physics of a chain has made is one row under it, folded until it is opened', () => {
  const chain = (id, n, on = '') => ({ id, name: id, named: false, stiff: true, on, bone: 0, joints: Array.from({ length: n + 1 }, (_, i) => [0, i]) });
  const made = (id, at = [0, 1]) => ({ ...keys('rotation', at, at), add: 'true', id });
  const bone = (id, ...motions) => ({ id, values: {}, sways: false, motions });
  const figure = layer('hero', [], {
    attributes: { rig: 'rig-1' },
    bones: [
      // Physics alone; with keys of the author's own and a track laid over them; and with its weight moved.
      bone('hair-1', made('track-1')), bone('hair-2', keys('rotation', [0, 3], [0, 1]), made('track-2'), made('track-9')), bone('hair-3', made('track-3'), keys('track-3.weight', [0], [1])),
      bone('scarf-1', made('track-4')),
    ],
  });
  const nature = tracks => ({ tracks, old: false, changed: false, loose: [], left: [] });
  const s = { ...scene, layers: [figure], rigs: { 'rig-1': [chain('hair', 3), chain('scarf', 1, 'hair')] }, physics: { 'hero/hair-1': nature(['track-1', 'track-2', 'track-3']), 'hero/scarf-1': nature(['track-4']) } };
  const names = { holder: id => id, property: (id, p) => p, effect: (l, e) => e, bone: (l, b) => b, track: (id, t) => t, physics: () => 'physics' };
  const shown = closed => sheetRows(s, ['hero'], closed, names).slice(1).map(r => `${r.depth} ${r.kind} ${r.label} ${r.of.length}${r.made ? ' made' : ''}`);
  const own = ['2 part hair-2 2', '3 track rotation 1', '4 track track-9 1'];
  assert.deepEqual(shown({ has: beginsFolded }), ['1 part hair 7', '2 part physics 4 made', ...own, '2 part scarf 1', '3 part physics 1 made']);
  // Opened, or where rows are searched, each track goes by its bone, what moves its weight after it.
  const opened = shown(new Set());
  assert.deepEqual(opened.slice(0, 7), ['1 part hair 7', '2 part physics 4 made', '3 track hair-1 1 made', '3 track hair-2 1 made', '3 track hair-3 1 made', '4 track track-3.weight 1 made', own[0]]);
  // Folded, its one row stands for every key of them, as a folded chain's does.
  const row = sheetRows(s, ['hero'], { has: beginsFolded }, names).find(r => r.made);
  assert.deepEqual(row.of.map(r => r.track ?? r.property), ['track-1', 'track-2', 'track-3', 'track-3.weight']);
  // No physics any more, its tracks are the author's, under what they add to.
  const { physics, ...kept } = s;
  assert.equal(sheetRows(kept, ['hero'], { has: beginsFolded }, names).filter(r => r.made).length, 0);
  assert.equal(sheetRows(kept, ['hero'], { has: beginsFolded }, names).length, 16);
});

test('the rows a row is under', () => {
  const names = { holder: id => id, property: (id, p) => p, effect: (l, e) => e, bone: (l, b) => b, track: (id, t) => t };
  const rows = sheetRows(scene, ['hero', '#camera'], new Set(), names), over = label => rowsOver(rows, rows.findIndex(r => r.label === label)).map(r => r.label);
  assert.deepEqual(over('track-1'), ['hero', 'x']);
  assert.deepEqual(over('glow-1.strength'), ['hero', 'glow-1']);
  assert.deepEqual(over('hero'), []);
  assert.deepEqual(rowsOver(rows, -1), []);
});

test('keys are selected, added to, toggled, kept where they went, and moved as the native side moves them', () => {
  const y = { id: 'hero', property: 'y' }, cam = { id: '#camera', property: 'scale' };
  let sel = selectKeys(new Map(), [{ ref: y, at: 6 }, { ref: y, at: 0 }], 'only');
  assert.deepEqual(sel.get(trackKey(y)).at, [0, 6]);
  sel = selectKeys(sel, [{ ref: y, at: 6 }, { ref: cam, at: 0 }], 'toggle');
  assert.deepEqual([...sel.values()].map(v => v.at), [[0], [0]]);
  sel = selectKeys(sel, [{ ref: cam, at: 0 }], 'remove');
  assert.equal(sel.size, 1);
  // Kept: those still there; moved: matched where they went.
  assert.deepEqual([...keepSelection(selectKeys(new Map(), [{ ref: y, at: 6 }, { ref: y, at: 7 }], 'only'), scene).values()].map(v => v.at), [[6]]);
  assert.deepEqual([...keepSelection(selectKeys(new Map(), [{ ref: y, at: 5 }], 'only'), scene, (_, at) => at + 1).values()].map(v => v.at), [[6]]);
  assert.equal(movedTo(6, 7, 1, 0, 12), 12);
  assert.equal(movedTo(6, 0, 0.5, 2, 12), 4);
});

test('keys dragged together stay within each of their runs', () => {
  // One track 12 s long with keys at 2 and 10, another 0.5 s long with one at 0.25: no further back than 0.25 s, no
  // further on than 0.25 s.
  assert.deepEqual(shiftRoom([{ at: [2, 10], length: 12 }, { at: [0.25], length: 0.5 }]), [-0.25, 0.25]);
  assert.deepEqual(shiftRoom([{ at: [0], length: 12 }]), [0, 12]);
  // Scaled about 6: the key at 10 reaches 12 at 1.5 times, the one at 2 reaches 0 at 1.5 times too.
  assert.equal(scaleRoom([{ at: [2, 10], length: 12, pivot: 6 }]), 1.5);
  assert.equal(scaleRoom([{ at: [6], length: 12, pivot: 6 }]), Infinity);
});

test('keys copied are pasted from the playhead, on the tracks they came from or another layer\'s same ones', () => {
  const sel = selectKeys(new Map(), [{ ref: { id: 'hero', property: 'y' }, at: 6 }, { ref: { id: 'hero', property: 'y' }, at: 12 }, { ref: { id: 'hero', property: 'x', track: 'track-1' }, at: 0 }], 'only');
  const c = copyKeys(sel, scene);
  assert.equal(c.holder, 'hero');
  assert.deepEqual(c.tracks.map(t => t.keys.map(k => `${k.at}=${k.value}`)), [['6=50', '12=100'], ['0=5']]);
  const there = pasted(c, 'leaf', () => 1);
  assert.deepEqual(there.map(k => `${k.ref.id}:${k.ref.property}${k.ref.track ? '+' : ''}@${k.key.at}`), ['leaf:y@7', 'leaf:y@13', 'leaf:x+@1']);
  assert.deepEqual(pasted(c, null, () => 0).map(k => k.key.at), [6, 12, 0]);
});

test('the ruler shows the main timeline however long the clock has played, and pages along it where it plays on', () => {
  const at = (t, loop) => { const v = rulerView(t, 12, loop, 0.05); return { from: v.from, span: +v.span.toFixed(6) }; };
  // Coming round to the start, always the main timeline.
  for (const t of [0, 6, 11.99, 12, 500]) assert.deepEqual(at(t, true), { from: 0, span: 12.6 });
  // Playing on: the same span, the stretch the moment is in.
  assert.deepEqual(at(12.5, false), { from: 0, span: 12.6 });
  assert.deepEqual(at(12.7, false), { from: 12, span: 12.6 });
  assert.deepEqual(at(30, false), { from: 24, span: 12.6 });
  assert.deepEqual(at(600.1, false), { from: 600, span: 12.6 });
  assert.equal(rulerView(3, 4.5, false, 0.05).span, 4.5 * (1 + 0.05));
});
