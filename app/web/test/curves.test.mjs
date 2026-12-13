// The curve editor's model (src/editor/curves.ts): eases as cubics, handles, keys moved with their handles, spans.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import {
  aligned, applied, bezierOf, bezierText, cornered, cutAt, fitted, flatOn, gridStep, handleMoved, handlesOf, handlesText, including, influenceOf, isAligned, movedKeys, shapeOf, shapeText,
  sideSet, spanOf, speedOf, stretchOf, turnsTogether,
} from '../src/editor/curves.ts';
import { keyOf, keysAt } from '../src/editor/sheet.ts';

const key = (at, v, ease = 'linear', bezier = []) => ({ at, v: Array.isArray(v) ? v : [v], ease, bezier });
const held = (at, v, handles) => ({ at, v: [v], ease: 'bezier', bezier: [], handles });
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

test('handles say heights as amounts of the value, so that a curve bulges between two keys of the same value', () => {
  // Up and back between two fives: the cubic's middle is three quarters of the way to handles of the same height.
  const flat = [held(0, 5, [1 / 3, 8, 2 / 3, 8]), key(2, 5)];
  close(keysAt(flat, 1)[0], 11);
  close(keysAt(flat, 0)[0], 5);
  close(keysAt(flat, 2)[0], 5);
  assert.deepEqual(keysAt([held(0, 5, [1 / 3, 8, 2 / 3, 8])], 1), [5]);
  for (const keys of [flat, [held(0, 5, [0.1, -3, 0.2, 12]), held(1, 5, [0, 40, 1, 0]), key(3, 7)]])
    for (let i = 0; i + 1 < keys.length; i++)
      for (let u = 0; u <= 1; u += 0.0625) {
        const t = keys[i].at + u * (keys[i + 1].at - keys[i].at);
        close(along(stretchOf(keys, i), t), keysAt(keys, t)[0], 1e-6);
      }
  // The same curve said both ways where the value changes.
  const parts = [key(0, 10, 'bezier', [0.2, 1.4, 0.7, -0.3]), key(1, 60)], amounts = [held(0, 10, [0.2, 70, 0.7, -65]), key(1, 60)];
  shapeOf(parts, 0).forEach((n, k) => close(n, shapeOf(amounts, 0)[k]));
  for (let t = 0; t <= 1; t += 0.1) close(keysAt(parts, t)[0], keysAt(amounts, t)[0], 1e-9);
  // As written and read back; what is shown times a hundred is written as it is.
  assert.equal(handlesText([1 / 3, 8.1234567, 0.5, -0]), '0.33333 8.12346 0.5 0');
  assert.deepEqual(shapeText({ handles: [0.5, 25, 0.5, -10] }, 0.01), { handles: '0.5 0.25 0.5 -0.1' });
  assert.deepEqual(shapeText({ bezier: [0.5, 2, 0.5, 1] }, 0.01), { bezier: '0.5 2 0.5 1' });
  assert.deepEqual(keyOf({ at: '1', value: '3', ease: 'bezier', handles: '0.2 4 0.8 -1' }), { at: 1, v: [3], ease: 'bezier', bezier: [], handles: [0.2, 4, 0.8, -1] });
});

// What the renderer's evaluator makes of the same keys (tests/scenetimeline_tests.cpp has this table too).
test('curves are the ones the renderer draws', () => {
  const keys = [held(0, 100, [0.25, 60, 0.6, -20]), held(2, 100, [0, 40, 0.9, 80]), key(3, 160, 'bezier', [0.3, -0.5, 0.2, 1.6]), key(5, 40)];
  const table = [
    [0, 100.0000], [0.4, 122.3986], [0.8, 117.4840], [1.2, 105.4898], [1.6, 97.3017], [2, 100.0000], [2.4, 169.3694],
    [2.8, 190.0192], [3.2, 168.9584], [3.6, 100.7759], [4, 43.4915], [4.4, 27.2561], [4.8, 32.3535],
  ];
  for (const [t, v] of table) close(keysAt(keys, t)[0], v, 1e-3, `at ${t}`);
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
  const made = (list, changes) => applied([{ id: 'a', keys: list, length: 4 }], { kind: 'ease', changes: changes.map(({ i, ...shape }) => ({ id: 'a', at: list[i].at, ease: 'bezier', ...shape })) }).after.get('a');
  const after = made(keys, out);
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
  // No farther across than the stretch, as high as it is put; no higher than the format takes once written.
  assert.deepEqual(handleMoved(keys, 1, 'out', { t: 9, v: 1e6 }, 0, false)[0].handles.slice(0, 2), [1, 1e6 - 10]);
  assert.equal(handlesText([1, 1e6, 0, -1e6]), '1 100000 0 -100000');
  // Nearly or quite upright, the partner is made shorter rather than out of all height, and stays on the line.
  for (const t of [2.001, 2]) {
    const up = made(keys, handleMoved(keys, 1, 'out', { t, v: 14 }, 0, true));
    assert.ok(isAligned(up, 1));
    close(handlesOf(up, 1).in.v, 10 - 100, 1e-6);
  }
});

test('on a stretch between two keys of the same value a handle goes where it is put, and its partner with it', () => {
  const keys = [key(0, 5, 'bezier', [0.3, 0, 0.7, 1]), key(1, 5, 'bezier', [0.3, 0.2, 0.6, 1]), key(2, 9)];
  assert.ok(!flatOn(keys, 1, 'in'));
  const [e] = handleMoved(keys, 0, 'out', { t: 0.5, v: 50 }, 0, false);
  assert.deepEqual(e, { i: 0, handles: [0.5, 45, 0.7, 0] });
  const [out, partner] = handleMoved(keys, 1, 'out', { t: 1.2, v: 7 }, 0, true);
  [0.2, 2, 0.6, 0].forEach((n, k) => close(out.handles[k], n));
  // 2 up over 0.2 s is 10 a second; the partner reaches 0.3 s back, so 3 down.
  assert.equal(partner.i, 0);
  [0.3, 0, 0.7, -3].forEach((n, k) => close(partner.handles[k], n));
  // Typed, too.
  const typed = sideSet(keys, 0, 'out', 0, { influence: 0.5, speed: 6 });
  assert.deepEqual(typed, { i: 0, handles: [0.5, 3, 0.7, 0] });
});

test('keys of several numbers keep one shape, in parts of the change', () => {
  const keys = [key(0, [5, 0], 'linear'), key(1, [5, 10])];
  assert.ok(flatOn(keys, 0, 'out', 0) && !flatOn(keys, 0, 'out', 1));
  assert.deepEqual(handleMoved(keys, 0, 'out', { t: 0.5, v: 1e6 }, 1, false), [{ i: 0, bezier: [0.5, 10, 2 / 3, 2 / 3] }]);
  assert.deepEqual(handleMoved(keys, 0, 'out', { t: 0.5, v: 50 }, 0, false), [{ i: 0, bezier: [0.5, 1 / 3, 2 / 3, 2 / 3] }]);
});

test('a key put into a stretch with handles leaves the curve as it was', () => {
  const keys = [held(0, 5, [0.2, 12, 0.6, -4]), held(2, 5, [0.3, 1, 0.7, 2]), key(3, 9)];
  assert.equal(cutAt(keys, 0.7), 0);
  assert.equal(cutAt(keys, 2), -1);
  assert.equal(cutAt(keys, 3.5), -1);
  const at = 0.7, v = keysAt(keys, at);
  const after = applied([{ id: 'a', keys, length: 4 }], { kind: 'add', id: 'a', at, v, ease: 'auto' }).after.get('a');
  assert.deepEqual(after.map(k => [k.at, k.ease]), [[0, 'bezier'], [0.7, 'bezier'], [2, 'bezier'], [3, 'linear']]);
  for (let t = 0; t <= 3; t += 0.05) close(keysAt(after, t)[0], keysAt(keys, t)[0], 1e-6, `at ${t}`);
});

test('influence and speed typed in', () => {
  const keys = [key(0, 0, 'linear'), key(2, 10, 'linear'), key(4, 0)];
  const e = sideSet(keys, 1, 'out', 0, { influence: 0.5, speed: -2 });
  const after = applied([{ id: 'a', keys, length: 4 }], { kind: 'ease', changes: [{ id: 'a', at: 2, ease: 'bezier', handles: e.handles }] }).after.get('a');
  close(influenceOf(after, 1, 'out'), 0.5);
  close(speedOf(after, 1, 'out'), -2);
  const i = sideSet(keys, 1, 'in', 0, { speed: 0 });
  assert.deepEqual(i.handles.map(n => +n.toFixed(6) || 0), [0.333333, 3.333333, 0.666667, 0]);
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
  assert.equal(m.shapes.length, 2);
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
  assert.deepEqual(movedKeys(keys, [0, 2], 0.5, 1, 4).shapes.map(b => b.at), [2.5]);
  // Handles stay as high by themselves: only a stretch that changes length is written again.
  const tall = [held(0, 0, [0.25, 5, 0.75, 0]), held(2, 10, [0.5, 0, 0.5, 0]), key(4, 0)];
  assert.deepEqual(movedKeys(tall, [2], 0, 6, 4).shapes, []);
  assert.deepEqual(movedKeys(tall, [2], 0.5, 6, 4).shapes.map(s => s.at), [0, 2.5]);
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
  // Opened up for a value typed, on the side it is on; left as it is where it has that already.
  assert.deepEqual(including({ lo: 5, hi: 10 }, [0]), { lo: -1, hi: 10 });
  assert.deepEqual(including({ lo: 0, hi: 5 }, [2, 10]), { lo: 0, hi: 11 });
  assert.deepEqual(including({ lo: 0, hi: 5 }, [0, 5]), { lo: 0, hi: 5 });
  assert.equal(gridStep(100, 280), 10);
  assert.equal(gridStep(1, 100), 0.5);
  assert.equal(gridStep(3000, 300), 500);
});

const round = { length: 10, rests: false };
const put = (keys, changes) => keys.map((k, i) => { const c = changes.find(x => x.i === i); return c ? { at: k.at, v: k.v, ease: 'bezier', bezier: c.bezier ?? [], ...(c.handles ? { handles: c.handles } : {}) } : k; });
test('in a loop of two keys a handle takes the one at the other end along, on the one stretch they share', () => {
  const keys = [key(0, 5, 'auto'), key(10, 5, 'auto')];
  assert.ok(turnsTogether(keys, 0, 0, round) && turnsTogether(keys, 1, 0, round) && !turnsTogether(keys, 0));
  const up = handleMoved(keys, 0, 'out', { t: 2, v: 25 }, 0, true, round);
  assert.equal(up.length, 1);
  const made = put(keys, up);
  close(speedOf(made, 0, 'out'), 10);
  close(speedOf(made, 1, 'in'), 10);
  close(influenceOf(made, 1, 'in'), 1 / 3);
  assert.ok(!cornered(made, round));
  // From the other end as well.
  const down = put(keys, handleMoved(keys, 1, 'in', { t: 8, v: 1 }, 0, true, round));
  close(speedOf(down, 1, 'in'), 2);
  close(speedOf(down, 0, 'out'), 2);
  // Broken apart, only the one moves, and the two stay apart until they are lined up again.
  const apart = put(made, handleMoved(made, 1, 'in', { t: 8, v: 25 }, 0, false, round));
  close(speedOf(apart, 0, 'out'), 10);
  close(speedOf(apart, 1, 'in'), -10);
  assert.ok(cornered(apart, round) && !turnsTogether(apart, 0, 0, round) && !cornered(apart, null) && !cornered(apart, { ...round, rests: true }));
  for (const i of [0, 1]) assert.ok(!cornered(put(apart, aligned(apart, i, 0, round)), round));
});
test('at the end of a loop a straight stretch is taken along by the handle on its other side', () => {
  const keys = [key(0, 0, 'linear'), key(4, 8, 'linear'), key(10, 0, 'linear')];
  assert.ok(cornered(keys, round) && turnsTogether(keys, 0, 0, round) && turnsTogether(keys, 2, 0, round) && !turnsTogether(keys, 1, 0, round));
  assert.ok(!cornered(put(keys, handleMoved(keys, 0, 'out', { t: 2, v: 6 }, 0, true, round)), round));
  // One that holds its value jumps on purpose.
  assert.ok(!cornered([key(0, 0, 'step'), key(4, 8, 'linear'), key(10, 0)], round));
});
