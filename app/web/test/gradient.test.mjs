// A gradient's colours, and the bands that the same list of colours can be (src/editor/gradient.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { bandsOf, colorAt, formatStops, MAX_BANDS, MAX_STOPS, moveEdge, parseStops, split, stopsOf, toBands, toGradient, widen, widest, widthOf, without } from '../src/editor/gradient.ts';

const bands = text => bandsOf(parseStops(text)), text = b => formatStops(stopsOf(b));
const THREE = '#FF0000 30%, #00FF00 30%, #00FF00 60%, #0000FF 60%';

test('colours that meet at one place are bands, and others a gradient', () => {
  assert.deepEqual(bands('#FF0000 50%, #0000FF 50%'), [{ color: '#FF0000', to: 50 }, { color: '#0000FF', to: 100 }]);
  assert.deepEqual(bands('#FF0000 33.3%, #00FF00 33.3%, #00FF00 66%, #0000FF 66%').map(b => b.to), [33.3, 66, 100]);
  for (const plain of ['#FF0000 0%', '#FF0000 0%, #0000FF 100%', '#FF0000 0%, #FF0000 100%', '#FF0000 50%, #0000FF 50%, #FFFFFF 100%', 'nothing']) assert.equal(bands(plain), null, plain);
});
test('as CSS writes them, with their ends, they are the same bands', () => {
  assert.equal(text(bands('#FF0000 0%, #FF0000 50%, #0000FF 50%, #0000FF 100%')), '#FF0000 50%, #0000FF 50%');
});
test('bands are written as the gradient that draws them, and read back', () => {
  for (const b of ['#FF0000 50%, #0000FF 50%', '#FF0000 20%, #00FF0080 20%, #00FF0080 65%, #0000FF 65%']) assert.equal(text(bands(b)), b);
  let most = toBands(parseStops('#FF0000 0%, #0000FF 100%'));
  while (most.length < MAX_BANDS) [most] = split(most, 0);
  assert.equal(stopsOf(most).length, MAX_STOPS);
  assert.deepEqual(bands(text(most)), most);
});
test('a gradient turned into bands keeps its colours, as wide as each other', () => {
  assert.equal(text(toBands(parseStops('#FF0000 0%, #00FF00 20%, #0000FF 100%'))), '#FF0000 33%, #00FF00 33%, #00FF00 67%, #0000FF 67%');
  assert.equal(formatStops(toGradient(bands('#FF0000 33%, #00FF00 33%, #00FF00 67%, #0000FF 67%'))), '#FF0000 0%, #00FF00 50%, #0000FF 100%');
  // More colours than there can be bands are taken from along it, its ends among them.
  const five = toBands(parseStops('#FF5E5E 0%, #FFB347 17%, #FFF06A 33%, #7CFF8A 50%, #5EC8FF 67%, #8F7CFF 83%, #E77CFF 100%'));
  assert.deepEqual([five.length, five[0].color, five[2].color, five[4].color], [MAX_BANDS, '#FF5E5E', '#7CFF8A', '#E77CFF']);
});
test('one colour makes two bands that can be told apart', () => {
  for (const c of ['#FFFFFF', '#000000', '#8FD3FF80']) {
    const two = toBands(parseStops(c + ' 0%'));
    assert.deepEqual([two.length, two[0].color], [2, c]);
    assert.notEqual(two[1].color, c);
    assert.equal(two[1].color.slice(7), c.slice(7));
  }
});
test('an edge moves between the edges either side of it', () => {
  const three = bands(THREE);
  assert.deepEqual([45, 80, 0].map(at => moveEdge(three, 0, at)[0].to), [45, 59, 1]);
  assert.deepEqual([45, 100, 0].map(at => moveEdge(three, 1, at)[1].to), [45, 99, 31]);
});
test('a width set takes its room from the next band, the last one from the one before', () => {
  const three = bands(THREE);
  assert.deepEqual(widen(three, 1, 50).map(b => b.to), [30, 80, 100]);
  assert.deepEqual(widen(three, 2, 50).map(b => b.to), [30, 50, 100]);
  three.forEach((_, i) => assert.equal(widthOf(widen(three, i, 500), i), widest(three, i)));
});
test('a band is halved for a new one, and one taken out leaves its room to its neighbour', () => {
  const two = bands('#FF0000 50%, #0000FF 50%'), [three, at] = split(two, 1);
  assert.deepEqual([three.map(b => b.to), at, three[2].color], [[50, 75, 100], 2, '#800080']);
  assert.deepEqual(without(three, 0).map(b => b.to), [75, 100]);
  assert.deepEqual(without(three, 1).map(b => b.to), [75, 100]);
  assert.deepEqual(without(three, 2).map(b => b.to), [50, 100]);
  // One too narrow to halve leaves it to the widest.
  assert.equal(split(widen(two, 0, 1), 0)[1], 2);
});
test('the colour at a place of a gradient is the one it shows there', () => {
  assert.deepEqual([0, 25, 100].map(at => colorAt(parseStops('#000000 0%, #FFFFFF 50%'), at)), ['#000000', '#808080', '#FFFFFF']);
});
