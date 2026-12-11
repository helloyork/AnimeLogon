// Where a dragged row of a theme's stack may go (src/editor/stackrows.ts), and how wide the Editor's columns
// are and how high its timeline is (src/editor/columnwidths.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { DOCK, dockDragged, dragged, LIMITS, parseColumns, parseDock } from '../src/editor/columnwidths.ts';
import { placeOf, rowAt, target } from '../src/editor/stackrows.ts';

// Top first, as the list has them: girl, ring, hills, clock. The ranges are the native side's, from the bottom.
const rows = [
  { id: 'girl', kind: 'layer', lowest: 2, highest: 3, backward: 2, forward: null },
  { id: 'ring', kind: 'component', lowest: 0, highest: 3, backward: 1, forward: 3 },
  { id: 'hills', kind: 'layer', lowest: 0, highest: 2, backward: 0, forward: 2 },
  { id: 'clock', kind: 'component', lowest: 0, highest: 3, backward: null, forward: 1 },
];

test('a place is counted from the bottom, a row from the top', () => {
  assert.deepEqual([0, 1, 2, 3].map(r => placeOf(r, 4)), [3, 2, 1, 0]);
});

test('a component goes anywhere', () => {
  for (const want of [0, 1, 2, 3]) assert.deepEqual(target(rows, 1, want), { row: want, stop: null });
});

test('a layer passes components and is held at the next layer, which is named', () => {
  assert.deepEqual(target(rows, 0, 1), { row: 1, stop: null });
  assert.deepEqual(target(rows, 0, 3), { row: 1, stop: 'hills' });
  assert.deepEqual(target(rows, 2, 0), { row: 1, stop: 'girl' });
  assert.deepEqual(target(rows, 2, 3), { row: 3, stop: null });
});

test('past the ends of the list nothing holds it but the list', () => {
  assert.deepEqual(target(rows, 0, -1), { row: 0, stop: null });
  assert.deepEqual(target(rows, 3, 4), { row: 3, stop: null });
});

test('rows of unequal height count by their middles', () => {
  const boxes = [{ top: 0, height: 48 }, { top: 52, height: 40 }, { top: 96, height: 48 }];
  assert.equal(rowAt(boxes, 1, 72), 1);
  assert.equal(rowAt(boxes, 1, 23), 0);
  assert.equal(rowAt(boxes, 1, 121), 2);
});

test('a column is held to its limits, folds when drawn in, and comes back as it was', () => {
  assert.deepEqual(dragged('left', 250.4, 0), { width: 250, folded: false });
  assert.deepEqual(dragged('left', 5000, 0), { width: LIMITS.left.max, folded: false });
  assert.deepEqual(dragged('right', LIMITS.right.min - 1, 300), { width: LIMITS.right.min, folded: false });
  assert.deepEqual(dragged('right', LIMITS.right.min / 2 - 1, 300), { width: 300, folded: true });
});

test('columns kept as something else are as they are at first', () => {
  const first = { left: { width: 0, folded: false }, right: { width: 0, folded: false } };
  for (const text of [null, '', '{', '3', '{"left":{"width":"wide","folded":1}}']) assert.deepEqual(parseColumns(text), first);
  assert.deepEqual(parseColumns('{"left":{"width":9000,"folded":true}}').left, { width: LIMITS.left.max, folded: true });
});

test('the timeline is held to its limits, folds when drawn down, and comes back as it was', () => {
  assert.deepEqual(dockDragged(240.6, 0), { height: 241, folded: false });
  assert.deepEqual(dockDragged(5000, 0), { height: DOCK.max, folded: false });
  assert.deepEqual(dockDragged(DOCK.min - 1, 300), { height: DOCK.min, folded: false });
  assert.deepEqual(dockDragged(DOCK.min / 2 - 1, 300), { height: 300, folded: true });
});

test('a timeline kept as something else is as it is at first', () => {
  for (const text of [null, '', '{', '3', '{"height":"high","folded":1}']) assert.deepEqual(parseDock(text), { height: 0, folded: false });
  assert.deepEqual(parseDock('{"height":9000,"folded":true}'), { height: DOCK.max, folded: true });
  assert.deepEqual(parseDock('{"height":40}'), { height: DOCK.min, folded: false });
});
