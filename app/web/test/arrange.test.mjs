// Where the themes of the library go while they are arranged (src/library/arrange.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { arranged, moved, placeAfter, placeAt, placeBy } from '../src/library/arrange.ts';

// Eight cards, three a row.
const boxes = Array.from({ length: 8 }, (_, i) => ({ left: (i % 3) * 110, top: Math.floor(i / 3) * 80, width: 100, height: 70 }));
const middle = i => [boxes[i].left + 50, boxes[i].top + 35];

test('a card held goes to the place nearest to its middle', () => {
  for (let i = 0; i < 8; i++) assert.equal(placeAt(boxes, 0, 7, ...middle(i)), i);
  assert.equal(placeAt(boxes, 0, 7, middle(4)[0] + 30, middle(4)[1] - 20), 4);
  // Past the last of them, beside it in its row cut short, and above the first.
  assert.equal(placeAt(boxes, 0, 7, 900, 900), 7);
  assert.equal(placeAt(boxes, 0, 7, middle(5)[0], middle(7)[1] - 10), 7);
  assert.equal(placeAt(boxes, 0, 7, -50, -300), 0);
});
test('and no further than its group', () => {
  assert.equal(placeAt(boxes, 2, 7, ...middle(0)), 2);
  assert.equal(placeAt(boxes, 0, 1, ...middle(7)), 1);
});
test('the arrow keys take one to the place beside it, or to the next row', () => {
  const by = (key, at, first = 0, last = 7) => placeBy(key, boxes, first, last, at);
  assert.deepEqual([by('ArrowLeft', 4), by('ArrowRight', 4), by('ArrowUp', 4), by('ArrowDown', 4)], [3, 5, 1, 7]);
  // Nowhere to go: the ends, a row that is not there, another group.
  assert.deepEqual([by('ArrowLeft', 0), by('ArrowRight', 7), by('ArrowUp', 1), by('ArrowDown', 5)], [0, 7, 1, 5]);
  assert.deepEqual([by('ArrowLeft', 2, 2), by('ArrowUp', 4, 2), by('ArrowDown', 0, 0, 1)], [2, 4, 0]);
  assert.equal(by('Home', 4), 4);
});
test('the others make room as the list comes to be', () => {
  const ids = [...'abcdefgh'];
  for (let from = 0; from < 8; from++)
    for (let to = 0; to < 8; to++) {
      const after = moved(ids, from, to);
      assert.deepEqual(ids.map((_, i) => placeAfter(i, from, to)), ids.map(id => after.indexOf(id)));
    }
});
test('the themes of a group change places among themselves alone', () => {
  assert.deepEqual(arranged([...'aFbGc'], ['G', 'F']), [...'aGbFc']);
  assert.deepEqual(arranged([...'aFbGc'], ['c', 'a', 'b']), [...'cFaGb']);
  assert.deepEqual(arranged([...'abc'], []), [...'abc']);
  // One gone meanwhile.
  assert.deepEqual(arranged([...'abc'], ['c', 'x', 'a']), [...'cba']);
});
