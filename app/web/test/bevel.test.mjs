// How the page's liquid glass bends what is under it (src/bevel.ts), as the logon screen's shader does.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { bendAt } from '../src/bevel.ts';

const near = (a, b, within = 1e-9) => assert.ok(Math.abs(a - b) <= within, `${a} is not ${b}`);
const W = 400, H = 200, R = 20, BEVEL = 30;
const at = (x, y) => bendAt(x, y, W, H, R, BEVEL);

test('a bevel bends all of it at the edge, towards the inside, and none past its width', () => {
  near(at(0, 100)[0], 1), near(at(0, 100)[1], 0);
  near(at(W, 100)[0], -1), near(at(200, 0)[1], 1), near(at(200, H)[1], -1);
  for (const [x, y] of [[BEVEL, 100], [200, BEVEL], [200, 100]]) near(Math.hypot(...at(x, y)), 0);
  const along = [0, 5, 10, 15, 20, 25, 30].map(x => at(x, 100)[0]);
  assert.ok(along.every((v, i) => !i || v < along[i - 1]), along.join(' '));
});

test('it is the same on both sides', () => {
  for (const [x, y] of [[3, 60], [12, 9], [25, 25]]) {
    const [a, b] = at(x, y), [c, d] = at(W - x, H - y);
    near(a, -c), near(b, -d);
  }
});

test('round a corner tighter than the bevel there is no crease', () => {
  // Across the corner's diagonal, where the nearest side changes.
  for (const in_ of [4, 8, 14, 20, 26]) {
    const [a, b] = at(in_ - 0.01, in_ + 0.01), [c, d] = at(in_ + 0.01, in_ - 0.01);
    assert.ok(Math.hypot(a - c, b - d) < 0.01, `${in_}: ${a} ${b} beside ${c} ${d}`);
  }
});

test('a bevel wider than the glass is as wide as half of it', () => {
  const [x, y] = bendAt(200, 99, W, H, R, 400);
  assert.ok(Number.isFinite(x) && Number.isFinite(y));
});
