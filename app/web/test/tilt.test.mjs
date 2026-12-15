import assert from 'node:assert/strict';
import { test } from 'node:test';
import { about, angled, cssTilt, depthAt, flat, flatAbout, laidOn, lieText, lieTo, longAs, mirrored, planeText, scaled, seen, seenAbout, seenAlong, tiltOf } from '../src/tilt.ts';

const near = (a, b, within = 1e-6) => assert.ok(Math.abs(a - b) <= within, `${a} is not ${b}`);

test('a panel that is not tilted has no tilt, and its points stay', () => {
  assert.equal(tiltOf(0, 0, 1, 100, 300, 100, 20), null);
  assert.equal(scaled(null, 2), null);
  const p = { x: 5, y: 7 };
  assert.deepEqual(seenAbout(null, { x: 1, y: 1 }, p), p);
  assert.deepEqual(flatAbout(null, { x: 1, y: 1 }, p), p);
});

test('the right goes away at a positive angle across, the top at one down', () => {
  const across = angled(0, 45, 600), down = angled(45, 0, 600);
  const height = x => seen(across, { x, y: 50 }).y - seen(across, { x, y: -50 }).y;
  assert.ok(height(-100) > 100 && height(100) < 100);
  const width = y => seen(down, { x: 50, y }).x - seen(down, { x: -50, y }).x;
  assert.ok(width(-100) < 100 && width(100) > 100);
  // As CSS's perspective() rotateX() rotateY() has it: x cos b / (1 + x sin b / eye).
  near(seen(across, { x: 100, y: 0 }).x, (100 * Math.SQRT1_2) / (1 + (100 * Math.SQRT1_2) / 600));
});

test('what is seen at a point is found again on the flat box', () => {
  const t = angled(-35, 60, 500), m = { x: 320, y: 180 };
  for (const p of [{ x: 120, y: 100 }, { x: 320, y: 180 }, { x: 500, y: 260 }]) {
    const back = flatAbout(t, m, seenAbout(t, m, p));
    near(back.x, p.x, 1e-6);
    near(back.y, p.y, 1e-6);
  }
});

test('past where the plane runs out of sight a point is far off the way there', () => {
  // The right goes away: the plane is never seen right of eye / tan(75 degrees).
  const t = angled(0, 75, 400), edge = 400 / Math.tan((75 * Math.PI) / 180);
  assert.ok(flat(t, { x: edge + 200, y: 0 }).x > 1e4);
});

test('the eye is twelve em away, nearer with more perspective, and never enlarges a part more than three times', () => {
  assert.deepEqual(tiltOf(10, 0, 1, 50, 100, 50, 0), angled(10, 0, 600));
  assert.deepEqual(tiltOf(10, 0, 2, 50, 100, 50, 0), angled(10, 0, 300));
  const t = tiltOf(0, 75, 3, 10, 1000, 10, 0), left = seen(t, { x: -500, y: 5 }).y - seen(t, { x: -500, y: -5 }).y;
  near(left, 30, 1e-6);
  // A box turned a quarter reaches as far across as it is tall.
  near(tiltOf(0, 75, 3, 10, 10, 1000, 90).g, t.g, 1e-9);
});

test('a box as many times as large is seen as many times as large', () => {
  const t = angled(20, 30, 500), p = { x: 80, y: -30 }, a = seen(t, p), b = seen(scaled(t, 2), { x: 160, y: -60 });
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

test('CSS is told the same plane, with how near each point is in its z', () => {
  const t = angled(10, -20, 300), css = cssTilt(t), eye = +/^perspective\(([\d.]+)px\)/.exec(css)[1];
  const m = /matrix3d\((.+)\)$/.exec(css)[1].split(', ').map(Number);
  for (const p of [{ x: 80, y: -40 }, { x: -120, y: 15 }]) {
    const z = m[2] * p.x + m[6] * p.y, w = 1 - z / eye, s = seen(t, p);
    near((m[0] * p.x + m[4] * p.y) / w, s.x, 1e-3);
    near((m[1] * p.x + m[5] * p.y) / w, s.y, 1e-3);
  }
  assert.ok(cssTilt({ a: 1, b: 0, d: 0, e: 1, g: 0, h: 0 }).startsWith('matrix3d('));
});

test('the same plane is told about another of its points', () => {
  const t = angled(25, -40, 350), o = { x: 60, y: -30 }, there = about(t, o), from = seen(t, o);
  for (const p of [{ x: 10, y: 20 }, { x: -90, y: 45 }]) {
    const direct = seen(t, { x: o.x + p.x, y: o.y + p.y }), rest = seen(there, p);
    near(from.x + rest.x, direct.x, 1e-9);
    near(from.y + rest.y, direct.y, 1e-9);
  }
});

const box = [{ x: 100, y: 100 }, { x: 500, y: 100 }, { x: 500, y: 180 }, { x: 100, y: 180 }];

test('a panel lies with its corners where they are put, whatever point of it is held', () => {
  const to = [{ x: 120, y: 90 }, { x: 470, y: 60 }, { x: 480, y: 230 }, { x: 130, y: 170 }];
  for (const o of [{ x: 100, y: 100 }, { x: 300, y: 140 }, { x: 500, y: 180 }]) {
    const { plane, at } = laidOn(box, to, o);
    box.forEach((p, i) => {
      const s = seen(plane, { x: p.x - o.x, y: p.y - o.y });
      near(at.x + s.x, to[i].x, 1e-6);
      near(at.y + s.y, to[i].y, 1e-6);
    });
  }
  // Where they are: no tilt at all.
  const still = laidOn(box, box, box[0]);
  assert.equal(planeText(still.plane, 40), '1 0 0 1 0 0');
});

test('a panel is not laid inside out, edge on, or past the eye', () => {
  const swapped = [box[1], box[0], box[3], box[2]], folded = [box[0], box[1], { x: 200, y: 110 }, box[3]], line = box.map(p => ({ x: p.x, y: 100 }));
  for (const to of [swapped, folded, line]) assert.equal(laidOn(box, to, box[0]), null);
});

test('what is set says the plane closely enough to put the corners back', () => {
  const to = [{ x: 120, y: 90 }, { x: 470, y: 60 }, { x: 480, y: 230 }, { x: 130, y: 170 }], o = { x: 300, y: 140 }, em = 80;
  const { plane, at } = laidOn(box, to, o), n = planeText(plane, em).split(' ').map(Number);
  assert.equal(n.length, 6);
  const read = { a: n[0], b: n[1], d: n[2], e: n[3], g: n[4] / em, h: n[5] / em };
  box.forEach((p, i) => {
    const s = seen(read, { x: p.x - o.x, y: p.y - o.y });
    near(at.x + s.x, to[i].x, 0.05);
    near(at.y + s.y, to[i].y, 0.05);
  });
});

const mirror = lie => ({ from: { x: 100, y: 184 }, along: { x: 1, y: 0 }, outward: { x: 0, y: 1 }, length: 400, across: 80, lie });

test('a reflection that lies straight is the box mirrored, and one laid has its far corner where it is put', () => {
  const m = mirror({ s: 0, b: 1, c: 0 });
  assert.deepEqual(mirrored(m), [{ x: 100, y: 184 }, { x: 500, y: 184 }, { x: 500, y: 264 }, { x: 100, y: 264 }]);
  const to = { x: 20, y: 214 }, lie = lieTo(m, 0, to), [start, end, farEnd, farStart] = mirrored({ ...m, lie });
  // The edge stays.
  near(start.x, 100), near(start.y, 184), near(end.x, 500), near(end.y, 184);
  near(farStart.x, to.x, 1e-9), near(farStart.y, to.y, 1e-9);
  // The far side runs alongside the edge, and the other far corner is still straight below its end.
  near(farEnd.y, to.y, 1e-9), near(farEnd.x, 500, 1e-9);
  // Then that one: the first keeps to its line from the edge.
  const then = lieTo({ ...m, lie }, 1, { x: 520, y: 244 }), far = mirrored({ ...m, lie: then });
  near(far[2].x, 520, 1e-9), near(far[2].y, 244, 1e-9);
  near((far[3].x - 100) / (far[3].y - 184), (to.x - 100) / (to.y - 184), 1e-9);
  assert.equal(lieText({ s: -1.5, b: 0.25, c: -0.002 }, 50), '-1.5 0.25 -0.1');
});

test('a reflection is not laid across its own edge, nor turned about', () => {
  const m = mirror({ s: 0, b: 1, c: 0 });
  assert.equal(lieTo(m, 0, { x: 100, y: 150 }), null);
  assert.equal(lieTo(m, 0, { x: 700, y: 220 }), null);
  assert.ok(depthAt({ a: 1, b: 0, d: 0, e: 1, g: 0, h: lieTo(m, 0, { x: 20, y: 214 }).c }, { x: 0, y: 80 }) > 0);
});
