// The Editor's list of layers and where a dragged row goes (src/editor/layerrows.ts), where a dragged effect goes
// in the right column (src/editor/effectstack.ts), and what a press on the stage picks and a dragged layer is
// drawn to (src/editor/scenesnap.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { dropEffectAt } from '../src/editor/effectstack.ts';
import { dropLayers, layerRows } from '../src/editor/layerrows.ts';
import { cutEdges, inside, picks, pointAt, quadOf, snapBox, snapPoint, within } from '../src/editor/scenesnap.ts';

const layer = (id, kind = 'layer', more = {}) => ({ id, kind, name: id, named: false, attributes: {}, mask: '', effects: [], motions: [], ...more });
const effect = id => ({ id, type: 'wave', name: '', mask: '', params: {} });
// From the bottom up: the background with two effects, a fill, a group of two, petals.
const scene = {
  name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [], settings: [],
  layers: [
    layer('sky', 'layer', { attributes: { full: 'true' }, effects: [effect('water-1'), effect('glow-1')] }),
    layer('fill'),
    layer('group', 'group', { layers: [layer('low'), layer('high')] }),
    layer('petals', 'particles'),
  ],
};
// The theme's stack: the fill, a clock, the group, the petals and a date over them all.
const item = (id, kind) => ({ id, kind, lowest: 0, highest: 4, backward: null, forward: null });
const stack = [item('fill', 'layer'), item('clock', 'component'), item('group', 'layer'), item('petals', 'layer'), item('date', 'component')];
const rows = layerRows(stack, scene, new Set());
const boxes = rows.map((_, i) => ({ top: i * 40, height: 40 }));
const at = key => rows.findIndex(r => r.key === key) * 40;
const drop = (ids, y, inset = 9) => {
  const d = dropLayers(rows, boxes, ids, y, inset);
  return d && (d.over === undefined ? [d.parent, d.at, d.into ?? ''] : d.over);
};

test('the list is top first, with what is in groups set in, and no rows for effects', () => {
  assert.deepEqual(rows.map(r => `${r.key}:${r.depth}`), ['date:0', 'petals:0', 'group:0', 'high:1', 'low:1', 'clock:0', 'fill:0', '#ground:0']);
  assert.equal(rows.find(r => r.key === '#ground').folds, false);
  assert.deepEqual(layerRows(stack, scene, new Set(['group', 'sky'])).map(r => r.key), ['date', 'petals', 'group', 'clock', 'fill', '#ground']);
});

test('a lowest layer that does not fill the picture is under the stack, over an empty background', () => {
  const free = { ...scene, layers: [layer('sky'), layer('fill')] }, list = layerRows([item('fill', 'layer'), item('clock', 'component')], free, new Set());
  assert.deepEqual(list.map(r => r.key), ['clock', 'fill', 'sky', '#ground']);
  const to = (ids, y) => dropLayers(list, boxes, ids, y, 9);
  assert.equal(to(['sky'], 5).over, 'clock');
  assert.equal(to(['fill'], 100).over, undefined);
  assert.deepEqual([to(['fill'], 135).parent, to(['fill'], 135).at], ['', 0]);
  assert.equal(to(['sky'], 45).over, 'fill');
});

test('the bones of a layer are under it, and fold with it', () => {
  const chain = id => ({ id, name: id, named: false, stiff: false, on: '', bone: 0, joints: [[0, 0], [0, 1]] });
  const figure = { ...scene, layers: [scene.layers[0], layer('girl', 'layer', { attributes: { rig: 'rig-1' }, effects: [effect('glow-2')] })], rigs: { 'rig-1': [chain('rest'), chain('bone-1')] } };
  const own = [item('girl', 'layer'), item('clock', 'component')], all = layerRows(own, figure, new Set(['sky']));
  assert.deepEqual(all.map(r => [r.key, r.kind, r.depth]), [['clock', 'component', 0], ['girl', 'layer', 0], ['girl/rest', 'bone', 1], ['girl/bone-1', 'bone', 1], ['#ground', 'ground', 0]]);
  assert.deepEqual(layerRows(own, figure, new Set(['sky', 'girl'])).map(r => r.key), ['clock', 'girl', '#ground']);
  // Nothing is dropped on them but what goes beside their layer.
  const boxes = all.map((_, i) => ({ top: i * 40, height: 40 })), d = dropLayers(all, boxes, ['girl'], 2 * 40 + 5, 30);
  assert.ok(!d || d.parent === '');
});

test('the chain that is posed lists its bones under it, unless it is one', () => {
  const chain = (id, n) => ({ id, name: id, named: false, stiff: false, on: '', bone: 0, joints: Array.from({ length: n + 1 }, (_, i) => [0, i]) });
  const figure = { ...scene, layers: [scene.layers[0], layer('girl', 'layer', { attributes: { rig: 'rig-1' } })], rigs: { 'rig-1': [chain('rest', 2), chain('bone-1', 1)] } };
  const bones = posed => layerRows([item('girl', 'layer')], figure, new Set(), posed).filter(r => r.kind === 'bone').map(r => [r.key, r.depth, r.n]);
  assert.deepEqual(bones('girl/rest'), [['girl/rest', 1, undefined], ['girl/rest#0', 2, 0], ['girl/rest#1', 2, 1], ['girl/bone-1', 1, undefined]]);
  assert.deepEqual(bones('girl/bone-1'), [['girl/rest', 1, undefined], ['girl/bone-1', 1, undefined]]);
});

test('without a picture that is animated there is the background alone', () => {
  assert.deepEqual(layerRows([item('clock', 'component')], null, new Set()).map(r => [r.key, r.id]), [['clock', 'clock'], ['#ground', '']]);
});

test('a row goes over or under the one it is dropped on, by its halves', () => {
  assert.equal(drop(['fill'], at('petals') + 5), 'petals');
  assert.equal(drop(['petals'], at('fill') + 5), 'fill');
  assert.equal(drop(['petals'], at('fill') + 35), '');
});

test('a layer goes among the components, and is not moved where it stays', () => {
  assert.equal(drop(['fill'], at('date') + 5), 'date');
  assert.equal(drop(['fill'], at('date') + 35), 'petals');
  assert.equal(drop(['petals'], at('clock') + 5), 'clock');
  assert.equal(drop(['petals'], at('clock') + 35), 'fill');
  assert.equal(drop(['petals'], at('date') + 35), null);
  assert.equal(drop(['petals'], at('petals') + 35), null);
  assert.equal(drop(['high', 'petals'], at('clock') + 35), 'fill');
});

test('into a group by its middle, and among what it holds', () => {
  assert.deepEqual(drop(['fill'], at('group') + 20), ['group', 2, 'group']);
  assert.deepEqual(drop(['fill'], at('low') + 5), ['group', 1, '']);
  assert.deepEqual(drop(['fill'], at('low') + 35), ['group', 0, '']);
});

test('under the last layer of a group, to the left of it, is under the group', () => {
  assert.equal(drop(['petals'], at('low') + 35, 0), 'clock');
});

test('never under the background', () => {
  for (const y of [at('#ground') + 35, 4000]) assert.equal(drop(['petals'], y), '');
});

test('a group does not go into itself', () => {
  assert.equal(drop(['group'], at('group') + 20), null);
  assert.equal(drop(['group'], at('low') + 5), null);
});

test('an effect goes among the effects of its layer, by the middles of their cards', () => {
  const middles = [50, 150, 250];
  assert.deepEqual(dropEffectAt(middles, 0, 280), { line: 3, at: 2 });
  assert.deepEqual(dropEffectAt(middles, 0, 200), { line: 2, at: 1 });
  assert.deepEqual(dropEffectAt(middles, 2, 10), { line: 0, at: 0 });
  assert.deepEqual(dropEffectAt(middles, 2, 120), { line: 1, at: 1 });
  assert.equal(dropEffectAt(middles, 1, 120), null);
  assert.equal(dropEffectAt(middles, 1, 180), null);
  assert.equal(dropEffectAt(middles, 0, 0), null);
  assert.equal(dropEffectAt(middles, 5, 0), null);
});

test('a press picks groups whole, and what is in one once it was gone into', () => {
  const under = ['high', 'low', 'fill', 'sky'];
  assert.deepEqual(picks(scene, under, null, 'sky'), ['group', 'fill']);
  assert.deepEqual(picks(scene, under, 'group', 'sky'), ['high', 'low', 'fill']);
  assert.deepEqual(picks(scene, ['sky'], null, 'sky'), []);
});

test('a place in a turned box, and back', () => {
  const q = quadOf([0.5, 0, 1, 0.5, 0.5, 1, 0, 0.5], 100, 100);  // a square on its corner
  assert.deepEqual(within(q, { x: 50, y: 50 }), { x: 0.5, y: 0.5 });
  assert.deepEqual(pointAt(q, 0.5, 0.5), { x: 50, y: 50 });
  assert.ok(inside(q, { x: 50, y: 5 }) && !inside(q, { x: 5, y: 5 }));
  assert.equal(within(quadOf([0, 0, 0, 0, 0, 1, 0, 1], 10, 10), { x: 0, y: 0 }), null);
});

test('a box is drawn to the nearest side or middle, and to no line too far away', () => {
  const stage = { left: 0, top: 0, right: 1000, bottom: 600 };
  const near = snapBox({ left: 396, top: 100, right: 596, bottom: 200 }, [stage], 6);  // its middle at 496
  assert.equal(near.dx, 4);
  assert.equal(near.dy, 0);
  assert.deepEqual(near.lines, [{ x1: 500, x2: 500, y1: 0, y2: 600 }]);
  assert.deepEqual(snapBox({ left: 380, top: 100, right: 580, bottom: 200 }, [stage], 6), { dx: 0, dy: 0, lines: [] });
  const corner = snapPoint({ x: 997, y: 303 }, true, true, [stage], 6);
  assert.deepEqual([corner.dx, corner.dy, corner.lines.length], [3, -3, 2]);
  assert.equal(snapPoint({ x: 997, y: 303 }, false, true, [stage], 6).dx, 0);
});

test('a box larger than the view is closed by dashes along the view\'s edges, and one in view by none', () => {
  const seen = { left: 0, top: 0, right: 100, bottom: 100 };
  assert.deepEqual(cutEdges(quadOf([0.1, 0.1, 0.9, 0.1, 0.9, 0.9, 0.1, 0.9], 100, 100), seen), []);
  // Past the view on the left, top and bottom: only its right side is in view, as with a cut-out layer pushed in.
  const wide = cutEdges(quadOf([-0.5, -0.2, 0.8, -0.2, 0.8, 1.2, -0.5, 1.2], 100, 100), seen);
  const sorted = wide.map(l => [l.x1, l.y1, l.x2, l.y2].map(Math.round)).sort((a, b) => a[0] - b[0] || a[1] - b[1]);
  assert.deepEqual(sorted, [[0, 0, 80, 0], [0, 100, 0, 0], [80, 100, 0, 100]]);
  // Wholly out of view: nothing to close.
  assert.deepEqual(cutEdges(quadOf([2, 2, 3, 2, 3, 3, 2, 3], 100, 100), seen), []);
  // Turned, past one corner: one stretch along each edge it crosses.
  const turned = cutEdges(quadOf([0.5, -0.3, 1.3, 0.5, 0.5, 1.3, -0.3, 0.5], 100, 100), seen);
  assert.equal(turned.length, 4);
});
