import assert from 'node:assert/strict';
import { test } from 'node:test';
import { arrange, CAPTION, COLUMN, GAP, isAtLeast, ROW, shown, withRating } from '../src/steam/wall.ts';

test('as many columns of one width as fit', () => {
  assert.equal(arrange([], COLUMN * 3 + GAP * 2).columns, 3);
  assert.equal(arrange([], COLUMN * 3 + GAP * 2 - 1).columns, 2);
  assert.equal(arrange([], 50).columns, 1);
  const { places } = arrange([1, 1, 1, 1], 1000);
  assert.equal(new Set(places.map(p => p.width)).size, 1);
  assert.ok(Math.abs(places[3].x + places[3].width - 1000) < 1e-6);
});

test('square cards fill their rows from the left', () => {
  const { places, height } = arrange([1, 1, 1, 1], COLUMN * 3 + GAP * 2);
  assert.deepEqual(places.map(p => Math.round(p.x / (COLUMN + GAP))), [0, 1, 2, 0]);
  assert.equal(places[3].y, COLUMN + CAPTION + ROW);
  assert.equal(height, 2 * (COLUMN + CAPTION + ROW));
});

test('a card goes into the shortest column, in its own proportions', () => {
  const { places } = arrange([0.5, 16 / 9, 1, 1], COLUMN * 3 + GAP * 2);
  assert.equal(places[0].picture, COLUMN * 2);
  assert.equal(places[1].picture, Math.round(COLUMN * 9 / 16));
  assert.equal(Math.round(places[3].x / (COLUMN + GAP)), 1);
});

test('cards added at the end move none', () => {
  const first = [1, 0.7, 1.8, 1, 1, 0.6, 1.2];
  const before = arrange(first, 900).places;
  assert.deepEqual(arrange([...first, 2, 0.5, 1], 900).places.slice(0, first.length), before);
});

test('proportions beyond reason are cut, and unknown ones are square', () => {
  assert.equal(shown(0.01), 9 / 21);
  assert.equal(shown(100), 32 / 9);
  assert.equal(shown(NaN), 1);
  assert.equal(shown(0), 1);
});

test('eighteen on the birthday, not the day before', () => {
  const today = new Date(2026, 11, 7, 15);
  assert.equal(isAtLeast(18, '2008-12-07', today), true);
  assert.equal(isAtLeast(18, '2008-12-08', today), false);
  assert.equal(isAtLeast(18, '1990-01-31', today), true);
  for (const wrong of ['', '2026-12-08', '2001-02-30', '1899-12-31', '90-01-01']) assert.equal(isAtLeast(18, wrong, today), null);
});

test('age ratings are shown each on its own, and never none', () => {
  const all = ['Everyone', 'Questionable', 'Mature'];
  assert.deepEqual(withRating(all, ['Everyone'], 'Mature', true), ['Everyone', 'Mature']);
  assert.deepEqual(withRating(all, ['Everyone', 'Mature'], 'Everyone', false), ['Mature']);
  assert.deepEqual(withRating(all, ['Mature'], 'Mature', false), ['Everyone']);
  assert.deepEqual(withRating(all, ['Everyone'], 'Everyone', false), ['Everyone']);
});
