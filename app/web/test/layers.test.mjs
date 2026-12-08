// The Editor's list of layers and where a dragged row goes (src/editor/layerrows.ts), and what a press on the
// stage picks and a dragged layer is drawn to (src/editor/scenesnap.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { dropEffect, dropLayers, layerRows } from '../src/editor/layerrows.ts';
import { inside, picks, pointAt, quadOf, snapBox, snapPoint, within } from '../src/editor/scenesnap.ts';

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
const stack = [{ id: 'clock', kind: 'component', lowest: 0, highest: 0, backward: null, forward: null }];
const rows = layerRows(stack, scene, new Set());
const boxes = rows.map((_, i) => ({ top: i * 40, height: 40 }));
const at = key => rows.findIndex(r => r.key === key) * 40;
const drop = (ids, y, inset = 9) => {
  const d = dropLayers(rows, boxes, ids, y, inset);
  return d && [d.parent, d.at, d.into ?? ''];
};

test('the list is top first, with what is in groups and the effects set in', () => {
  assert.deepEqual(rows.map(r => `${r.key}:${r.depth}`), ['clock:0', 'petals:0', 'group:0', 'high:1', 'low:1', 'fill:0', '#ground:0', 'sky/water-1:1', 'sky/glow-1:1']);
  assert.deepEqual(layerRows(stack, scene, new Set(['group', 'sky'])).map(r => r.key), ['clock', 'petals', 'group', 'fill', '#ground']);
});

test('the bones of a layer are under it, before its effects, and fold with it', () => {
  const chain = id => ({ id, name: id, named: false, stiff: false, on: '', bone: 0, joints: [[0, 0], [0, 1]] });
  const figure = { ...scene, layers: [scene.layers[0], layer('girl', 'layer', { attributes: { rig: 'rig-1' }, effects: [effect('glow-2')] })], rigs: { 'rig-1': [chain('rest'), chain('bone-1')] } };
  const all = layerRows(stack, figure, new Set(['sky']));
  assert.deepEqual(all.map(r => [r.key, r.kind, r.depth]), [['clock', 'component', 0], ['girl', 'layer', 0], ['girl/rest', 'bone', 1], ['girl/bone-1', 'bone', 1], ['girl/glow-2', 'effect', 1], ['#ground', 'ground', 0]]);
  assert.deepEqual(layerRows(stack, figure, new Set(['sky', 'girl'])).map(r => r.key), ['clock', 'girl', '#ground']);
  // Nothing is dropped on them but what goes beside their layer.
  const boxes = all.map((_, i) => ({ top: i * 40, height: 40 })), d = dropLayers(all, boxes, ['girl'], 2 * 40 + 5, 30);
  assert.ok(!d || d.parent === '');
});

test('layers that the stack has are where the stack has them', () => {
  const both = layerRows([{ ...stack[0], id: 'petals' }, stack[0]], scene, new Set(['group', 'sky']));
  assert.deepEqual(both.map(r => r.key), ['clock', 'petals', 'group', 'fill', '#ground']);
  const over = layerRows([stack[0], { ...stack[0], id: 'petals' }], scene, new Set(['group', 'sky']));
  assert.deepEqual(over.map(r => r.key), ['petals', 'clock', 'group', 'fill', '#ground']);
});

test('without a picture that is animated there is the background alone', () => {
  assert.deepEqual(layerRows(stack, null, new Set()).map(r => [r.key, r.id]), [['clock', 'clock'], ['#ground', '']]);
});

test('a row goes over or under the one it is dropped on, by its halves', () => {
  assert.deepEqual(drop(['fill'], at('petals') + 5), ['', 4, '']);
  assert.deepEqual(drop(['petals'], at('fill') + 5), ['', 2, '']);
  assert.deepEqual(drop(['petals'], at('fill') + 35), ['', 1, '']);
});

test('into a group by its middle, and among what it holds', () => {
  assert.deepEqual(drop(['fill'], at('group') + 20), ['group', 2, 'group']);
  assert.deepEqual(drop(['fill'], at('low') + 5), ['group', 1, '']);
  assert.deepEqual(drop(['fill'], at('low') + 35), ['group', 0, '']);
});

test('under the last layer of a group, to the left of it, is under the group', () => {
  assert.deepEqual(drop(['petals'], at('low') + 35, 0), ['', 2, '']);
});

test('never among the components nor under the background', () => {
  assert.deepEqual(drop(['fill'], at('clock') + 5), ['', 4, '']);
  for (const y of [at('#ground') + 35, at('sky/glow-1') + 20, 4000]) assert.deepEqual(drop(['petals'], y), ['', 1, '']);
});

test('a group does not go into itself', () => {
  assert.equal(drop(['group'], at('group') + 20), null);
  assert.equal(drop(['group'], at('low') + 5), null);
});

test('an effect goes among the effects of its layer', () => {
  assert.deepEqual(dropEffect(rows, boxes, 'sky/water-1', at('sky/glow-1') + 35), { line: 9, at: 1 });
  assert.deepEqual(dropEffect(rows, boxes, 'sky/glow-1', at('sky/water-1') + 5), { line: 7, at: 0 });
  assert.equal(dropEffect(rows, boxes, 'sky/glow-1', 0)?.at, 0);
  assert.equal(dropEffect(rows, boxes, 'sky/water-1', at('sky/water-1') + 30), null);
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
