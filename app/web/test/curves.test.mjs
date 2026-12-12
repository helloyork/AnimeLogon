// The curve editor's model (src/editor/curves.ts): eases as cubics, handles, keys moved with their handles, spans.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import {
  aligned, applied, bezierOf, bezierText, fitted, flatOn, gridStep, handleMoved, handlesOf, influenceOf, isAligned, movedKeys, sideSet, spanOf, speedOf, stretchOf,
} from '../src/editor/curves.ts';
import { keysAt } from '../src/editor/sheet.ts';

const key = (at, v, ease = 'linear', bezier = []) => ({ at, v: Array.isArray(v) ? v : [v], ease, bezier });
const close = (a, b, within = 1e-6, what = '') => assert.ok(Math.abs(a - b) <= within, `${what} ${a} is not ${b}`);
// A stretch's cubic at time t, found as the reader finds it: x(s) = t solved, then y(s).
function along(p, t) {
  const cubic = (s, a, b, c, d) => (1 - s) ** 3 * a + 3 * (1 - s) ** 2 * s * b + 3 * (1 - s) * s * s * c + s ** 3 * d;
  let lo = 0, hi = 1, s = 0.5;
  for (let i = 0; i < 60; i++) { s = (lo + hi) / 2; if (cubic(s, p[0].t, p[1].t, p[2].t, p[3].t) < t) lo = s; else hi = s; }
  return cubic(s, p[0].v, p[1].v, p[2].v, p[3].v);
}

test('every ease but a step is the cubic its control points draw, the automatic one included', () => {
  for (const ease of ['linear', 'smooth', 'in', 'out', 'auto']) {
    const keys = [key(0, 10, ease), key(2, 40, ease), key(3, 20, ease), key(5, 25, ease)];
    for (let i = 0; i + 1 < keys.length; i++) {
      const p = stretchOf(keys, i);
      for (let u = 0; u <= 1; u += 0.125) {
        const t = keys[i].at + u * (keys[i + 1].at - keys[i].at);
        close(along(p, t), keysAt(keys, t)[0], 1e-6, `${ease} ${i} ${u}`);
      }
    }
  }
  const b = [key(0, 0, 'bezier', [0.2, 1.4, 0.7, -0.3]), key(1, 5)];
  assert.deepEqual(bezierOf(b, 0), [0.2, 1.4, 0.7, -0.3]);
  for (let t = 0; t <= 1; t += 0.1) close(along(stretchOf(b, 0), t), keysAt(b, t)[0], 1e-6);
  assert.equal(bezierOf([key(0, 0, 'step'), key(1, 1)], 0), null);
  assert.equal(bezierOf([key(0, 0)], 0), null);
});

test('handles: none before the first key or after the last, none on a step', () => {
  const keys = [key(0, 0, 'auto'), key(1, 10, 'step'), key(2, 0, 'linear'), key(3, 5)];
  assert.equal(handlesOf(keys, 0).in, null);
  assert.ok(handlesOf(keys, 0).out);
  assert.equal(handlesOf(keys, 1).out, null);
  assert.equal(handlesOf(keys, 2).in, null);
  assert.equal(handlesOf(keys, 3).out, null);
  // An automatic curve has no corner at a key between two others.
  const smooth = [key(0, 0, 'auto'), key(1, 10, 'auto'), key(3, 40, 'auto'), key(4, 41, 'auto')];
  assert.ok(isAligned(smooth, 1));
  assert.ok(isAligned(smooth, 2));
  assert.ok(!isAligned([key(0, 0), key(1, 10), key(2, 0)], 1));
});

test('a handle dragged moves its control point; with its partner, the two stay on a line through the key', () => {
  const keys = [key(0, 0, 'auto'), key(2, 10, 'auto'), key(4, 4, 'auto')];
  const out = handleMoved(keys, 1, 'out', { t: 2.5, v: 14 }, 0, true);
  assert.equal(out.length, 2);
  const after = applied([{ id: 'a', keys, length: 4 }], { kind: 'ease', changes: out.map(e => ({ id: 'a', at: keys[e.i].at, ease: 'bezier', bezier: e.bezier })) }).after.get('a');
  const h = handlesOf(after, 1);
  close(h.out.t, 2.5);
  close(h.out.v, 14);
  assert.ok(isAligned(after, 1));
  close(speedOf(after, 1, 'out'), 8);
  close(speedOf(after, 1, 'in'), 8);
  // The in-handle kept how far back it reaches.
  close(influenceOf(after, 1, 'in'), 1 / 3);
  // Broken apart: only the one dragged.
  const alone = handleMoved(keys, 1, 'in', { t: 1.5, v: 2 }, 0, false);
  assert.equal(alone.length, 1);
  assert.equal(alone[0].i, 0);
  // No farther across than the stretch, no higher than the format takes.
  const far = handleMoved(keys, 1, 'out', { t: 9, v: 1e6 }, 0, false)[0].bezier;
  assert.equal(far[0], 1);
  assert.equal(far[1], -10);  // the stretch goes down, so up is below nothing
});

test('on a flat stretch a handle keeps its height, and its partner does too', () => {
  const keys = [key(0, 5, 'bezier', [0.3, 0, 0.7, 1]), key(1, 5, 'bezier', [0.3, 0.2, 0.6, 1]), key(2, 9)];
  assert.ok(flatOn(keys, 1, 'in'));
  const [e] = handleMoved(keys, 0, 'out', { t: 0.5, v: 50 }, 0, false);
  assert.deepEqual(e.bezier, [0.5, 0, 0.7, 1]);
  for (const x of handleMoved(keys, 1, 'out', { t: 1.2, v: 7 }, 0, true)) for (const n of x.bezier) assert.ok(Number.isFinite(n));
});

test('influence and speed typed in', () => {
  const keys = [key(0, 0, 'linear'), key(2, 10, 'linear'), key(4, 0)];
  const e = sideSet(keys, 1, 'out', 0, { influence: 0.5, speed: -2 });
  const after = applied([{ id: 'a', keys, length: 4 }], { kind: 'ease', changes: [{ id: 'a', at: 2, ease: 'bezier', bezier: e.bezier }] }).after.get('a');
  close(influenceOf(after, 1, 'out'), 0.5);
  close(speedOf(after, 1, 'out'), -2);
  const i = sideSet(keys, 1, 'in', 0, { speed: 0 });
  assert.deepEqual(i.bezier.map(n => +n.toFixed(6)), [0.333333, 0.333333, 0.666667, 1]);
  assert.equal(bezierText([1 / 3, 0, 0.123456789, 1]), '0.33333 0 0.12346 1');
  // The last key's in-handle turned onto nothing: there is no out-handle to line up with.
  assert.deepEqual(aligned(keys, 2), []);
  const a = aligned([key(0, 0, 'linear'), key(1, 10, 'smooth'), key(2, 0)], 1);
  assert.equal(a.length, 1);
  assert.equal(a[0].i, 0);
});

test('keys moved keep their handles as long and as high as they were', () => {
  const keys = [key(0, 0, 'bezier', [0.25, 0.5, 0.75, 1]), key(2, 10, 'bezier', [0.5, 0, 0.5, 1]), key(4, 0)];
  const before = [handlesOf(keys, 0).out, handlesOf(keys, 1).in, handlesOf(keys, 1).out, handlesOf(keys, 2).in];
  const m = movedKeys(keys, [2], 0.5, 6, 4);
  assert.deepEqual(m.keys.map(k => [k.at, k.v[0]]), [[0, 0], [2.5, 16], [4, 0]]);
  assert.equal(m.beziers.length, 2);
  const h = [handlesOf(m.keys, 0).out, handlesOf(m.keys, 1).in, handlesOf(m.keys, 1).out, handlesOf(m.keys, 2).in];
  // From their own keys: the first key's out-handle and the last's in-handle stay where they were...
  close(h[0].t - 0, before[0].t - 0, 1e-9);
  close(h[0].v, before[0].v, 1e-9);
  close(h[3].t - 4, before[3].t - 4, 1e-9);
  close(h[3].v, before[3].v, 1e-9);
  // ...and the moved key's go with it.
  close(h[1].t - 2.5, before[1].t - 2, 1e-9);
  close(h[1].v - 16, before[1].v - 10, 1e-9);
  close(h[2].t - 2.5, before[2].t - 2, 1e-9);
  close(h[2].v - 16, before[2].v - 10, 1e-9);
  // Two keys of a stretch moved together leave it as it was; the next one, whose end stays, changes.
  assert.deepEqual(movedKeys(keys, [0, 2], 0.5, 1, 4).beziers.map(b => b.at), [2.5]);
  // Kept within the run; one landing on one that stays takes its place; a colour's value is not moved.
  assert.deepEqual(movedKeys(keys, [4], 3, 0, 4).keys.map(k => k.at), [0, 2, 4]);
  assert.deepEqual(movedKeys(keys, [0], 2, 0, 4).keys.map(k => [k.at, k.v[0]]), [[2, 0], [4, 0]]);
  assert.deepEqual(movedKeys([key(0, [1, 0, 0, 1]), key(1, [0, 0, 1, 1])], [0], 0.5, 3, 1, true).keys[0].v, [1, 0, 0, 1]);
});

test('changes as whole curves: values, keys added and taken away', () => {
  const curves = [{ id: 'a', keys: [key(0, 0, 'auto'), key(1, 2, 'auto')], length: 1 }, { id: 'b', keys: [key(0, 5)], length: 1 }];
  assert.deepEqual(applied(curves, { kind: 'value', id: 'a', at: 1, v: [3] }).after.get('a').map(k => k.v[0]), [0, 3]);
  const added = applied(curves, { kind: 'add', id: 'a', at: 0.5, v: [9], ease: 'linear' }).after.get('a');
  assert.deepEqual(added.map(k => [k.at, k.v[0], k.ease]), [[0, 0, 'auto'], [0.5, 9, 'linear'], [1, 2, 'auto']]);
  const gone = applied(curves, { kind: 'remove', picked: new Map([['a', [0]], ['b', [0]]]) }).after;
  assert.deepEqual(gone.get('a').map(k => k.at), [1]);
  assert.deepEqual(gone.get('b'), []);
  const moved = applied(curves, { kind: 'move', picked: new Map([['b', [0]]]), by: 0.25, dv: -1 });
  assert.equal(moved.after.has('a'), false);
  assert.deepEqual(moved.after.get('b').map(k => [k.at, k.v[0]]), [[0.25, 4]]);
});

test('the room the values take, and lines across them', () => {
  const curves = [{ id: 'a', keys: [key(0, 0, 'bezier', [0.5, 2, 0.5, 1]), key(1, 10)], length: 1 }, { id: 'b', keys: [key(0, -3), key(1, 1)], length: 1 }];
  assert.deepEqual(spanOf(curves), [-3, 20]);
  // A key picked, with its handle: the linear stretch's control point a third of the way back.
  const [lo, hi] = spanOf(curves, new Map([['b', [1]]]));
  close(lo, -1 / 3);
  assert.equal(hi, 1);
  assert.equal(spanOf(curves, new Map()), null);
  assert.deepEqual(fitted([0, 10]), { lo: -1, hi: 11 });
  assert.deepEqual(fitted([5, 5]), { lo: 4, hi: 6 });
  assert.equal(gridStep(100, 280), 10);
  assert.equal(gridStep(1, 100), 0.5);
  assert.equal(gridStep(3000, 300), 500);
});
