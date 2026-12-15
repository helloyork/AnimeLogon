// Picking a shape's vertices on the stage and what a drag of them sends (src/editor/shapemath.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { combine, dragEdit, dragOf, inRect, nearestVertex, onStage, spanOfPicked } from '../src/editor/shapemath.ts';

// A box 200 wide and 100 high at (10, 20), upright.
const box = [{ x: 10, y: 20 }, { x: 210, y: 20 }, { x: 210, y: 120 }, { x: 10, y: 120 }];
const places = [0, 0, 0.5, 0.5, 1, 1, 0.25, 0.75];

test('vertices are placed on the stage through the layer\'s box', () => {
  assert.deepEqual([...onStage(places, box)], [10, 20, 110, 70, 210, 120, 60, 95]);
  // Turned a quarter: across the box is down the stage.
  const turned = [{ x: 100, y: 0 }, { x: 100, y: 200 }, { x: 0, y: 200 }, { x: 0, y: 0 }];
  assert.deepEqual([...onStage([1, 0, 0, 1], turned)], [100, 200, 0, 0]);
});

test('a press takes the nearest vertex within reach, and none farther', () => {
  const stage = onStage(places, box);
  assert.equal(nearestVertex(stage, { x: 112, y: 68 }, 7), 1);
  assert.equal(nearestVertex(stage, { x: 130, y: 70 }, 7), -1);
});

test('a rectangle picks what is in it, either way it is drawn', () => {
  const stage = onStage(places, box);
  assert.deepEqual(inRect(stage, { x: 0, y: 0 }, { x: 120, y: 100 }), [0, 1, 3]);
  assert.deepEqual(inRect(stage, { x: 120, y: 100 }, { x: 0, y: 0 }), [0, 1, 3]);
});

test('a pick replaces, adds to or takes from those picked', () => {
  assert.deepEqual(combine([1, 4], [2, 1], 'replace'), [1, 2]);
  assert.deepEqual(combine([1, 4], [2, 1], 'add'), [1, 2, 4]);
  assert.deepEqual(combine([1, 4], [2, 1], 'remove'), [4]);
});

test('the rectangle round those picked', () => {
  const stage = onStage(places, box);
  assert.deepEqual(spanOfPicked(stage, [1, 3]), { left: 60, top: 70, right: 110, bottom: 95 });
  assert.equal(spanOfPicked(stage, []), null);
});

test('a drag moves, scales and turns as the pointer goes', () => {
  const units = { width: 16383, height: 8191.5 }, about = { x: 0.5, y: 0.5 };
  assert.deepEqual(dragOf('move', about, { x: 0.2, y: 0.2 }, { x: 0.3, y: 0.1 }, units).move.map(v => +v.toFixed(6)), [0.1, -0.1]);
  assert.deepEqual(dragOf('scale', about, { x: 0.7, y: 0.6 }, { x: 0.9, y: 0.65 }, units).scale.map(v => +v.toFixed(6)), [2, 1.5]);
  // Alike across and down with Shift: as far as the corner is from where it is scaled about.
  const even = dragOf('scale', about, { x: 0.6, y: 0.5 }, { x: 0.7, y: 0.5 }, units, true).scale;
  assert.deepEqual(even.map(v => +v.toFixed(6)), [2, 2]);
  // A quarter turn clockwise as seen, in units where the box is twice as wide as high.
  const turn = dragOf('turn', about, { x: 0.75, y: 0.5 }, { x: 0.5, y: 1 }, units).turn;
  assert.equal(+turn.toFixed(3), 90);
  assert.equal(+dragOf('turn', about, { x: 0.75, y: 0.5 }, { x: 0.5, y: 0 }, units).turn.toFixed(3), -90);
  // Nothing to scale by along a side the pointer started level with.
  assert.deepEqual(dragOf('scale', about, { x: 0.5, y: 0.6 }, { x: 0.8, y: 0.7 }, units).scale.map(v => +v.toFixed(6)), [1, 2]);
});

test('the edit of a drag is rounded for the native side', () => {
  assert.deepEqual(dragEdit('shape-1', [3, 4], { x: 1 / 3, y: 0.5 }, { move: [0.1234567891, 0], scale: [1, 1], turn: 12.3456789 }),
    { do: 'shapeDrag', shape: 'shape-1', vertices: [3, 4], about: [0.333333, 0.5], move: [0.123457, 0], scale: [1, 1], turn: 12.345679 });
});
