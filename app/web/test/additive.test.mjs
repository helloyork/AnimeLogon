// What additive tracks come to (src/editor/sheet.ts): values with everything that moves them mixed, held to the table the
// renderer is held to; what is muted and played alone; and where their rows are.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import table from '../../../tests/additivevalues.h';
import { addedTo, motionsOf, resultAt, sheetRows, trackKey, weightAt } from '../src/editor/sheet.ts';

const scenes = [...table.matchAll(/R"\(([\s\S]*?)\)"/g)].map(m => JSON.parse(m[1]));

// What is written for a value, as the panel finds it: an attribute, an effect's parameter, a bone's or a track's weight.
const REST = { 'scale-x': '1', 'scale-y': '1', scale: '1', opacity: '1' };
function writtenIn(s, holder, property) {
  if (!holder || holder === '#camera') return REST[property] ?? '0';
  const slash = holder.indexOf('/'), id = slash > 0 ? holder.slice(0, slash) : holder;
  const layer = s.layers.find(l => l.id === id), dot = property.indexOf('.');
  const motion = dot > 0 && motionsOf(s, holder).find(m => m.id === property.slice(0, dot));
  if (motion) return motion.weight ?? '1';
  if (slash > 0) return layer.bones?.find(b => b.id === holder.slice(slash + 1))?.values[property] ?? REST[property] ?? '0';
  if (dot > 0) return layer.effects.find(e => e.id === property.slice(0, dot)).params[property.slice(dot + 1)] ?? '0';
  return layer.attributes[property] ?? REST[property] ?? '0';
}

test('every kind of motion mixed comes to what the renderer makes of it', () => {
  assert.ok(scenes.length >= 6);
  let checked = 0, added = 0, worst = 0;
  for (const { scene, values } of scenes) for (const { on, property, at } of values) {
    const written = writtenIn(scene, on, property);
    added += addedTo(scene, on, property).length;
    for (const [t, v] of at) {
      const r = resultAt(scene, on, property, t, written);
      assert.ok(r, `${on} ${property}`);
      const clamped = property === 'opacity' || property === 'weight' ? Math.min(1, Math.max(0, r[0])) : r[0];
      const off = Math.abs(clamped - v) / Math.max(1, Math.abs(v));
      worst = Math.max(worst, off);
      assert.ok(off < 1e-3, `${on} ${property} at ${t}: ${clamped}, not ${v}`);
      checked++;
    }
  }
  assert.ok(checked >= 700 && added > 20, `${checked} ${added}`);
  console.log(`  ${checked} values, ${added} additive tracks, at most ${worst.toExponential(1)} off`);
});

const keys = (property, values, more = {}) => ({ kind: 'keys', property, keys: values.map((v, i) => ({ at: String(i * 4), value: String(v), ease: 'linear' })), ...more });
const extra = (id, property, values, more = {}) => keys(property, values, { add: 'true', id, ...more });
const scene = (motions, tracks = {}) => ({
  name: 'S', width: 1920, height: 1080, length: 12, still: 0, clips: [{ id: 'clip-1', name: '', length: '4' }], tracks,
  layers: [{ id: 'hair', kind: 'layer', name: 'Hair', named: true, attributes: { x: '100', rig: 'rig-1' }, mask: '', effects: [], motions }],
  camera: { motions: [] }, assets: [], settings: [{ id: 'much', kind: 'number', label: 'Much', default: '0.25', min: 0, max: 1 }],
});

test('a muted track adds nothing, and one played alone adds to what is written and nothing else', () => {
  const motions = [keys('x', [200, 300]), extra('track-1', 'x', [10, 10], { weight: '0.5' }), extra('track-2', 'x', [7, 7]), { kind: 'wave', property: 'x', amplitude: '20', period: '8', phase: '0.25' }];
  const at = (s, how) => resultAt(s, 'hair', 'x', 0, '100', how)[0];
  assert.equal(at(scene(motions)), 200 + 5 + 7 + 20);
  assert.equal(at(scene(motions), { plain: true }), 212);
  assert.equal(at(scene(motions, { 'track-2': { name: '', muted: true } })), 225);
  assert.equal(at(scene(motions, { 'track-2': { name: '', muted: true } }), { solo: new Set(['track-2']) }), 107);
  assert.equal(at(scene(motions), { solo: new Set(['track-1']) }), 105);
  // One of another value played alone changes nothing here.
  assert.equal(at(scene(motions), { solo: new Set(['track-9']) }), 232);
});

test('a weight may be a setting, or moved itself, and stays from 0 to 1', () => {
  const s = scene([extra('track-1', 'x', [10, 10], { weight: '$much' }), extra('track-2', 'x', [10, 10], { weight: '1' }), keys('track-2.weight', [0, 2])]);
  const [a, b] = addedTo(s, 'hair', 'x');
  assert.equal(weightAt(s, 'hair', a, 0), 0.25);
  assert.equal(weightAt(s, 'hair', b, 1), 0.5);
  assert.equal(weightAt(s, 'hair', b, 3), 1);
  assert.equal(resultAt(s, 'hair', 'x', 1, '100')[0], 107.5);
});

test('what follows an input nobody has said is not known', () => {
  const s = scene([{ kind: 'drive', property: 'x', by: 'audio.bass', from: '0', to: '10' }]);
  assert.equal(resultAt(s, 'hair', 'x', 0, '100'), null);
  assert.equal(resultAt(s, 'hair', 'x', 0, '100', { inputs: () => 0.5 })[0], 5);
  assert.equal(resultAt(scene([{ kind: 'drive', property: 'x', by: 'clock.day', range: '0.5 1', from: '0', to: '10' }]), 'hair', 'x', 0, '100', { inputs: () => 0.75 })[0], 5);
});

const names = { holder: id => id, property: (id, p) => p, effect: (l, e) => e, bone: (l, b) => b, track: (id, t) => t };
const rows = (s, clip) => sheetRows(s, ['hair'], new Set(), names, clip).slice(1).map(r => [r.label, r.depth, r.of.length]);

test('additive tracks are listed under the value they add to, each with its weight under it', () => {
  const s = scene([keys('track-2.weight', [0, 1]), extra('track-1', 'x', [1, 1]), keys('y', [0, 1]), extra('track-2', 'x', [1, 1], { clip: 'clip-1' }), keys('x', [0, 1]), extra('track-3', 'rotation', [1, 1])]);
  assert.deepEqual(rows(s), [['x', 1, 1], ['track-1', 2, 1], ['track-2', 2, 1], ['track-2.weight', 3, 1], ['y', 1, 1], ['rotation', 1, 0], ['track-3', 2, 1]]);
  // In a clip, what the track is of stays as a heading without its keys.
  assert.deepEqual(rows(s, 'clip-1'), [['x', 1, 0], ['track-2', 2, 1]]);
  // An effect's is under the effect with it.
  const glow = scene([keys('track-1.weight', [0, 1]), extra('track-1', 'glow-1.strength', [1, 1])]);
  glow.layers = glow.layers.map(l => ({ ...l, effects: [{ id: 'glow-1', type: 'glow', values: {} }] }));
  assert.deepEqual(rows(glow), [['glow-1', 1, 2], ['glow-1.strength', 2, 0], ['track-1', 3, 1], ['track-1.weight', 4, 1]]);
  const all = sheetRows(scene([extra('track-1', 'x', [1])], { 'track-1': { name: '', muted: true } }), ['hair'], new Set(), names);
  assert.equal(all[2].muted, true);
  assert.equal(new Set(all.map(r => r.ref && trackKey(r.ref))).size, 3);
});
