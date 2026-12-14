import assert from 'node:assert/strict';
import { test } from 'node:test';
import { cssTilt, flat, flatAbout, longAs, scaled, seen, seenAbout, seenAlong, tiltOf } from '../src/tilt.ts';

const near = (a, b, within = 1e-6) => assert.ok(Math.abs(a - b) <= within, `${a} is not ${b}`);

test('a panel that is not tilted has no tilt, and its points stay', () => {
  assert.equal(tiltOf(0, 0, 1, 100, 300, 100, 20), null);
  assert.equal(scaled(null, 2), null);
  const p = { x: 5, y: 7 };
  assert.deepEqual(seenAbout(null, { x: 1, y: 1 }, p), p);
  assert.deepEqual(flatAbout(null, { x: 1, y: 1 }, p), p);
});

test('the right goes away at a positive angle across, the top at one down', () => {
  const across = { x: 0, y: 45, eye: 600 }, down = { x: 45, y: 0, eye: 600 };
  const height = x => seen(across, { x, y: 50 }).y - seen(across, { x, y: -50 }).y;
  assert.ok(height(-100) > 100 && height(100) < 100);
  const width = y => seen(down, { x: 50, y }).x - seen(down, { x: -50, y }).x;
  assert.ok(width(-100) < 100 && width(100) > 100);
  // As CSS's perspective() rotateX() rotateY() has it: x cos b / (1 + x sin b / eye).
  near(seen(across, { x: 100, y: 0 }).x, (100 * Math.SQRT1_2) / (1 + (100 * Math.SQRT1_2) / 600));
});

test('what is seen at a point is found again on the flat box', () => {
  const t = { x: -35, y: 60, eye: 500 }, m = { x: 320, y: 180 };
  for (const p of [{ x: 120, y: 100 }, { x: 320, y: 180 }, { x: 500, y: 260 }]) {
    const back = flatAbout(t, m, seenAbout(t, m, p));
    near(back.x, p.x, 1e-6);
    near(back.y, p.y, 1e-6);
  }
});

test('past where the plane runs out of sight a point is far off the way there', () => {
  // The right goes away: the plane is never seen right of eye / tan(75 degrees).
  const t = { x: 0, y: 75, eye: 400 }, edge = 400 / Math.tan((75 * Math.PI) / 180);
  assert.ok(flat(t, { x: edge + 200, y: 0 }).x > 1e4);
});

test('the eye is twelve em away, nearer with more perspective, and never enlarges a part more than three times', () => {
  assert.equal(tiltOf(10, 0, 1, 50, 100, 50, 0).eye, 600);
  assert.equal(tiltOf(10, 0, 2, 50, 100, 50, 0).eye, 300);
  const t = tiltOf(0, 75, 3, 10, 1000, 10, 0), left = seen(t, { x: -500, y: 5 }).y - seen(t, { x: -500, y: -5 }).y;
  near(left, 30, 1e-6);
  // A box turned a quarter reaches as far across as it is tall.
  near(tiltOf(0, 75, 3, 10, 10, 1000, 90).eye, t.eye, 1e-6);
});

test('a box as many times as large is seen as many times as large', () => {
  const t = { x: 20, y: 30, eye: 500 }, p = { x: 80, y: -30 }, a = seen(t, p), b = seen(scaled(t, 2), { x: 160, y: -60 });
  near(b.x, 2 * a.x);
  near(b.y, 2 * a.y);
});

test('a box is as long as it must be to be seen as long as asked', () => {
  for (const [x, y, turn, across] of [[0, 50, 0, true], [-40, 20, 30, true], [35, -60, -12, false]]) {
    const tilted = (w, h) => tiltOf(x, y, 1.5, 40, w, h, turn);
    const [w, h] = across ? [460, 90] : [200, 310];
    const length = seenAlong(tilted(w, h), across, w, h, turn).length;
    near(longAs(length, 10, 2000, across, 200, 90, turn, tilted), across ? 460 : 310, 0.01);
  }
  // No longer and no shorter than it may be.
  const tilted = (w, h) => tiltOf(0, 50, 1, 40, w, h, 0);
  near(longAs(1e9, 10, 500, true, 200, 90, 0, tilted), 500, 0.01);
  near(longAs(0, 10, 500, true, 200, 90, 0, tilted), 10, 0.01);
});

test('CSS is told the same three', () => {
  assert.equal(cssTilt({ x: 10, y: -20, eye: 300 }), 'perspective(300.000px) rotateX(10deg) rotateY(-20deg)');
});
