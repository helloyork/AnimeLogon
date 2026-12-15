// The curve editor's model, as plain data (CurveCanvas.tsx draws it): each ease of the scene format as the cubic it is
// between two keys, the handles a key shows on either side, what a handle dragged makes of the curve, keys moved in
// time and value with their handles kept as they lay, and the room the values take.
//
// A key's ease shapes the way from it to the next (common/src/scenegraph.cpp KeysAt): every ease but a step is a cubic
// through two control points. They are keys' handles: the first the out-handle of the key the stretch starts from, the
// second the in-handle of the key it ends at. An ease="bezier" writes them in one of two forms, the x of each a part of
// the way across, 0 to 1, in both:
//   handles="x1 v1 x2 v2": each height an amount of the property's own, v1 above the first key's value and v2 above the
//     second's. This is what the editor writes: a handle is where it was dragged to, however little the value changes
//     from one key to the next, and stays as high as it is when a key's value changes.
//   bezier="x1 y1 x2 y2": from (0,0) to (1,1) of the stretch, the heights as parts of the change of value, within -10 to
//     10; between two keys of the same value it is flat whatever they say. It is read and drawn as ever, and written for
//     keys of several numbers and for colours, which go through one shape together.
import { isClosed, kept, meets, seamed, type Loop } from './loops';
import { keysAt, movedTo, parameterAt, slope, type Key } from './sheet';
import { KEY_APART, type Ease } from './tracks';

export type Bezier = [number, number, number, number];
export type Handles = [number, number, number, number];
// A stretch's control points in the form they are written in.
export interface Shape { bezier?: Bezier; handles?: Handles }
export interface Point { t: number; v: number }
// How far a control point may go above or below its stretch, as the reader takes it: a `bezier`'s as a part of the
// change of value, a `handles`'s as an amount.
export const MOST_Y = 10;
export const MOST_HANDLE = 1e5;
const THIRD = 1 / 3;
const clamp = (x: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, x));
const comp = (k: Key, c: number) => k.v[c] ?? k.v[0] ?? 0;
// Whether every key is one number: those curves are written with `handles`.
const single = (keys: Key[]) => keys.every(k => k.v.length <= 1);

/* --- eases as cubics --- */
// The control points of the stretch from key i to the next as a `bezier` would say them, for component c of the value;
// null for a step, which holds and then jumps, after the last key, and for `handles`, which need not have a `bezier` of
// the same shape. An automatic ease is the cubic Hermite curve the reader works out, which with its control points a
// third of the way in from either end is exactly a cubic of this kind.
export function bezierOf(keys: Key[], i: number, c = 0): Bezier | null {
  const k = keys[i], n = keys[i + 1];
  if (!k || !n || k.handles) return null;
  switch (k.ease) {
    case 'step': return null;
    case 'smooth': return [THIRD, 0, 2 * THIRD, 1];
    case 'in': return [THIRD, 0, 2 * THIRD, THIRD];
    case 'out': return [THIRD, 2 * THIRD, 2 * THIRD, 1];
    case 'bezier': {
      const [x1 = 0.25, y1 = 0.1, x2 = 0.25, y2 = 1] = k.bezier;
      return [x1, y1, x2, y2];
    }
    case 'auto': {
      const dt = n.at - k.at, dv = comp(n, c) - comp(k, c);
      if (!(dt > 0) || dv === 0) return [THIRD, 0, 2 * THIRD, 1];
      return [THIRD, (slope(keys, i, c) * dt) / 3 / dv, 2 * THIRD, 1 - (slope(keys, i + 1, c) * dt) / 3 / dv];
    }
    default: return [THIRD, THIRD, 2 * THIRD, 2 * THIRD];
  }
}
// The same control points as `handles` say them, whatever form they are written in; null where there are none.
export function shapeOf(keys: Key[], i: number, c = 0): Handles | null {
  const k = keys[i], n = keys[i + 1];
  if (!k || !n) return null;
  if (k.handles) return [k.handles[0] ?? THIRD, k.handles[1] ?? 0, k.handles[2] ?? 2 * THIRD, k.handles[3] ?? 0];
  const b = bezierOf(keys, i, c), dv = comp(n, c) - comp(k, c);
  return b && [b[0], b[1] * dv, b[2], (b[3] - 1) * dv];
}
// The four points of the stretch from key i to the next, in the keys' own time and value; null where it is a step.
export function stretchOf(keys: Key[], i: number, c = 0): [Point, Point, Point, Point] | null {
  const s = shapeOf(keys, i, c);
  if (!s) return null;
  const a = keys[i], n = keys[i + 1], dt = n.at - a.at, va = comp(a, c), vb = comp(n, c);
  return [{ t: a.at, v: va }, { t: a.at + s[0] * dt, v: va + s[1] }, { t: a.at + s[2] * dt, v: vb + s[3] }, { t: n.at, v: vb }];
}
// Key i's handles: `in` from the stretch that comes to it, `out` from the one that leaves it; null where there is none.
export function handlesOf(keys: Key[], i: number, c = 0): { in: Point | null; out: Point | null } {
  return { in: i > 0 ? stretchOf(keys, i - 1, c)?.[2] ?? null : null, out: stretchOf(keys, i, c)?.[1] ?? null };
}

/* --- how steep a handle is --- */
const steepness = (rise: number, run: number) => (run > 1e-12 ? rise / run : rise > 0 ? Infinity : rise < 0 ? -Infinity : 0);
// How fast the value goes as it leaves key i (`out`) or comes to it (`in`), in value a unit of time: a handle's slope.
// Infinite where a handle stands upright, null where there is no handle.
export function speedOf(keys: Key[], i: number, side: 'in' | 'out', c = 0): number | null {
  const s = side === 'out' ? i : i - 1, b = s >= 0 ? shapeOf(keys, s, c) : null;
  if (!b) return null;
  const dt = keys[s + 1].at - keys[s].at;
  return side === 'out' ? steepness(b[1], b[0] * dt) : steepness(-b[3], (1 - b[2]) * dt);
}
// How far across its stretch a handle reaches, 0 to 1: its influence.
export function influenceOf(keys: Key[], i: number, side: 'in' | 'out', c = 0): number | null {
  const b = side === 'out' ? shapeOf(keys, i, c) : i > 0 ? shapeOf(keys, i - 1, c) : null;
  return b ? (side === 'out' ? b[0] : 1 - b[2]) : null;
}
// Whether a handle on that side of key i has no height to change: there is none, or the keys are several numbers, whose
// shape is a `bezier`, and this one does not change over the stretch.
export function flatOn(keys: Key[], i: number, side: 'in' | 'out', c = 0): boolean {
  const s = side === 'out' ? i : i - 1;
  return !keys[s] || !keys[s + 1] || (!single(keys) && comp(keys[s + 1], c) === comp(keys[s], c));
}
// Whether key i's two handles lie on one line through it, so that the curve has no corner there: a key with handles
// on both sides whose slopes are the same, to within what writing the numbers rounds away.
export function isAligned(keys: Key[], i: number, c = 0, loop: Loop | null = null): boolean {
  const n = keys.length - 1, round = (i === 0 || i === n) && meets(keys, loop);
  const a = speedOf(keys, round ? n : i, 'in', c), b = speedOf(keys, round ? 0 : i, 'out', c);
  if (a === null || b === null) return false;
  if (!Number.isFinite(a) || !Number.isFinite(b)) return a === b;
  const steep = (s: number) => Math.abs((comp(keys[s + 1], c) - comp(keys[s], c)) / Math.max(1e-12, keys[s + 1].at - keys[s].at));
  return Math.abs(a - b) <= 0.01 * Math.max(Math.abs(a), Math.abs(b)) + 1e-4 * Math.max(steep(round ? n - 1 : i - 1), steep(round ? 0 : i)) + 1e-12;
}
// Whether a handle of key i dragged takes the one on its other side along: where the two lie on one line; and at the end
// of a loop, where the curve is to come round without a corner, also where either stretch there is not shaped by hand
// yet. Two that were, and were broken apart, stay so.
export function turnsTogether(keys: Key[], i: number, c = 0, loop: Loop | null = null): boolean {
  const n = keys.length - 1;
  return isAligned(keys, i, c, loop) || ((i === 0 || i === n) && meets(keys, loop) && !(keys[0].ease === 'bezier' && keys[n - 1].ease === 'bezier'));
}
// Whether a track of one number comes round with a corner: its curve goes through the end of the loop at another speed
// than it starts from. One that holds its value there jumps as it is meant to.
export const cornered = (keys: Key[], loop: Loop | null) =>
  meets(keys, loop) && single(keys) && keys[0].ease !== 'step' && keys[keys.length - 2].ease !== 'step' && !isAligned(keys, 0, 0, loop);

/* --- handles changed --- */
// The control points a stretch is to have, by the index of the key it starts from.
export interface EaseChange extends Shape { i: number }
// The stretch from key i given these control points, for component c, in the form its curve is written in. As a
// `bezier`, a height is no more than the reader takes, and stays as it was where the value does not change.
function shaped(keys: Key[], i: number, c: number, to: Handles): EaseChange {
  if (single(keys)) return { i, handles: to };
  const dv = comp(keys[i + 1], c) - comp(keys[i], c), was = bezierOf(keys, i, c)!;
  if (dv === 0) return { i, bezier: [to[0], was[1], to[2], was[3]] };
  return { i, bezier: [to[0], clamp(to[1] / dv, -MOST_Y, MOST_Y), to[2], clamp(1 + to[3] / dv, -MOST_Y, MOST_Y)] };
}
// How high a handle `across` long (of a stretch that changes by `dv`, and `was` high) is to be, to go `steep` as the one
// on its key's other side does, which is `dragged` high. Nearly upright, it would be out of all height: it is no higher
// than ten times that one or that change, and made shorter instead.
function turned(steep: number, across: number, dv: number, was: number, dragged: number): { run: number; rise: number } {
  const most = Math.max(MOST_Y * Math.max(Math.abs(dv), Math.abs(dragged)), Math.abs(was)), rise = across === 0 ? 0 : steep * across;
  return Math.abs(rise) <= most ? { run: across, rise } : { run: most / Math.abs(steep), rise: Math.sign(steep) * most };
}

// Key i's handle on `side` dragged to `to` (its own time and value, component c), no farther across than the stretch.
// With `together`, the handle on its other side turns with it to stay on one line through the key, as long as it was;
// without, only this one moves (the handles are broken apart).
//
// `loop` where the keys go round it: the first key and the last are one then, the first one's out-handle and the last
// one's in-handle the two on either side of it.
export function handleMoved(keys: Key[], i: number, side: 'in' | 'out', to: Point, c: number, together: boolean, loop: Loop | null = null): EaseChange[] {
  const out = side === 'out', s = out ? i : i - 1, shape = s >= 0 ? shapeOf(keys, s, c) : null;
  if (!shape) return [];
  const dt = keys[s + 1].at - keys[s].at, x = clamp((to.t - keys[s].at) / dt, 0, 1), rise = to.v - comp(keys[i], c);
  const changes = [shaped(keys, s, c, out ? [x, rise, shape[2], shape[3]] : [shape[0], shape[1], x, rise])];
  // The other stretch, which the partner is on.
  const round = meets(keys, loop), across = out && round && i === 0, back = !out && round && i === keys.length - 1;
  const o = across ? keys.length - 2 : back ? 0 : out ? i - 1 : i, other = o >= 0 ? shapeOf(keys, o, c) : null;
  // Broken apart at the end of a loop, the other one stays as it is drawn, which by itself it would not.
  if (!together && other && o !== s && (across || back) && (keys[o].handles || keys[o].ease === 'auto')) changes.push({ i: o, handles: other });
  if (!together || !other) return changes;
  const length = keys[o + 1].at - keys[o].at, dv = comp(keys[o + 1], c) - comp(keys[o], c);
  const steep = out ? steepness(rise, x * dt) : steepness(-rise, (1 - x) * dt);
  const was = out ? other[3] : other[1], part = turned(steep, (out ? 1 - other[2] : other[0]) * length, dv, was, rise);
  const reach = part.run / length;
  // A loop of two keys has both on its one stretch.
  if (o === s) return [shaped(keys, s, c, out ? [x, rise, 1 - reach, -part.rise] : [reach, part.rise, x, rise])];
  changes.push(shaped(keys, o, c, out ? [other[0], other[1], 1 - reach, -part.rise] : [reach, part.rise, other[2], other[3]]));
  return changes;
}
// Key i's handle on `side` given an influence (0 to 1) and a speed (value a unit of time), as typed.
export function sideSet(keys: Key[], i: number, side: 'in' | 'out', c: number, set: { influence?: number; speed?: number }): EaseChange | null {
  const s = side === 'out' ? i : i - 1, shape = s >= 0 ? shapeOf(keys, s, c) : null;
  if (!shape) return null;
  const influence = clamp(set.influence ?? influenceOf(keys, i, side, c)!, 0, 1);
  const was = speedOf(keys, i, side, c)!, speed = set.speed ?? (Number.isFinite(was) ? was : 0);
  const rise = speed * influence * (keys[s + 1].at - keys[s].at);
  return shaped(keys, s, c, side === 'out' ? [influence, rise, shape[2], shape[3]] : [shape[0], shape[1], 1 - influence, -rise]);
}
// Key i's in-handle turned onto the line of its out-handle; at the end of a loop, the last key's onto the first one's.
// Nothing where it has no other to line up with.
export function aligned(keys: Key[], i: number, c = 0, loop: Loop | null = null): EaseChange[] {
  const n = keys.length - 1, round = (i === 0 || i === n) && meets(keys, loop);
  const out = handlesOf(keys, round ? 0 : i, c).out, into = handlesOf(keys, round ? n : i, c).in;
  if (!into || !out) return [];
  return handleMoved(keys, round ? 0 : i, 'out', out, c, true, loop).filter(e => e.i === (round ? n : i) - 1);
}
// Control points as the format writes them. `times` is what a handle's height is multiplied by on the way: one over what
// the values are shown times.
export const bezierText = (b: Bezier) => b.map(n => String(+n.toFixed(5))).join(' ');
export const handlesText = (h: Handles, times = 1) => scaled(h, times).map((n, k) => String(+(k % 2 ? clamp(n, -MOST_HANDLE, MOST_HANDLE) : n).toFixed(5) || 0)).join(' ');
export const shapeText = (s: Shape, times = 1) => (s.handles ? { handles: handlesText(s.handles, times) } : s.bezier ? { bezier: bezierText(s.bezier) } : {});
export const scaled = (h: number[], times: number): Handles => [h[0], h[1] * times, h[2], h[3] * times];
// A key that goes on to the next as `ease` says, with these control points or, without, those it has.
function easedKey(k: Key, ease: string, shape: Shape = {}): Key {
  const { handles: was, ...rest } = k;
  if (ease !== 'bezier') return { ...rest, ease, bezier: [] };
  const handles = shape.handles ?? (shape.bezier ? undefined : was);
  return handles ? { ...rest, ease, bezier: [], handles: [...handles] } : { ...rest, ease, bezier: [...(shape.bezier ?? k.bezier)] };
}

/* --- a key put into a stretch --- */
// Where a key put at `at` would cut a stretch with handles in two: the index of the key the stretch starts from, else -1.
export function cutAt(keys: Key[], at: number): number {
  const i = keys.filter(k => k.at < at).length - 1;
  return i >= 0 && i + 1 < keys.length && keys[i].handles && !keys.some(k => near(k.at, at)) ? i : -1;
}
// The handles of its two parts, which keep the shape the curve has (scenegraph.cpp CutHandles).
function cut(keys: Key[], i: number, at: number): [Handles, Handles] {
  const h = shapeOf(keys, i)!, change = comp(keys[i + 1], 0) - comp(keys[i], 0);
  const u = clamp((at - keys[i].at) / (keys[i + 1].at - keys[i].at), 1e-9, 1 - 1e-9), s = parameterAt(h[0], h[2], u);
  const mid = (a: [number, number], b: [number, number]): [number, number] => [a[0] + (b[0] - a[0]) * s, a[1] + (b[1] - a[1]) * s];
  const a = mid([0, 0], [h[0], h[1]]), b = mid([h[0], h[1]], [h[2], change + h[3]]), c = mid([h[2], change + h[3]], [1, change]);
  const ab = mid(a, b), bc = mid(b, c), on = mid(ab, bc), part = (x: number) => clamp(x, 0, 1);
  return [
    [part(a[0] / u), a[1], part(ab[0] / u), ab[1] - on[1]],
    [part((bc[0] - u) / (1 - u)), bc[1] - on[1], part((c[0] - u) / (1 - u)), c[1] - change],
  ];
}

/* --- keys moved --- */
// Keys of a curve after a change, and the stretches whose control points changed with it: by the time of the key each
// starts from.
export interface Moved { keys: Key[]; shapes: ({ at: number } & Shape)[] }
const near = (a: number, b: number) => Math.abs(a - b) < KEY_APART;

// The keys at `at` (as written) moved by `by` in time and `dv` in value (not a colour's), kept within 0..length; one
// landing where one stays takes its place (app/src/sceneedit.cpp MoveKeys). A stretch with control points of its own
// whose keys were neighbours before as after keeps its handles as long and as high as they were, from their keys, as
// keys are moved in an animation program, rather than stretching them with it; within what the format takes.
//
// `still`: the key among them that keeps its time, the one that closes a loop (loops.ts). `scale` takes them to so many
// times as far from `pivot` first; then the stretches keep their handles as they are written, as parts of them.
export function movedKeys(keys: Key[], at: number[], by: number, dv: number, length: number, colour = false, low = 0, still: number | null = null, scale?: { times: number; pivot: number }): Moved {
  const moving = keys.map(k => at.some(a => near(a, k.at)));
  const placed = keys.map((k, was) => ({
    was,
    moved: moving[was],
    key: moving[was] ? { ...k, at: still !== null && near(k.at, still) ? k.at : scale ? movedTo(k.at, by, scale.times, scale.pivot, length, low) : clamp(k.at + by, low, length), v: colour ? k.v : k.v.map(x => x + dv) } : k,
  }));
  const landed = placed.filter(p => p.moved).map(p => p.key.at);
  const kept = placed.filter(p => p.moved || !landed.some(a => near(a, p.key.at))).sort((a, b) => a.key.at - b.key.at || a.was - b.was);
  const shapes: Moved['shapes'] = [];
  for (let j = 0; j + 1 < kept.length; j++) {
    const a = kept[j], b = kept[j + 1];
    if (scale || a.key.ease !== 'bezier' || !(a.moved || b.moved) || b.was !== a.was + 1) continue;
    const from = shapeOf(keys, a.was)!, dt = keys[b.was].at - keys[a.was].at, dt2 = b.key.at - a.key.at;
    const dv0 = comp(keys[b.was], 0) - comp(keys[a.was], 0), dv2 = comp(b.key, 0) - comp(a.key, 0);
    if (!(dt2 > 0)) continue;
    const next: Handles = [clamp((from[0] * dt) / dt2, 0, 1), from[1], clamp(1 - ((1 - from[2]) * dt) / dt2, 0, 1), from[3]];
    // As it is written it stays so by itself: the same run, and for a `bezier` the same change of value.
    if (Math.abs(next[0] - from[0]) < 1e-6 && Math.abs(next[2] - from[2]) < 1e-6 && (a.key.handles || Math.abs(dv2 - dv0) < 1e-9 * Math.max(1, Math.abs(dv0)))) continue;
    const { i: _, ...shape } = shaped([a.key, b.key], 0, 0, next);
    a.key = easedKey(a.key, 'bezier', shape);
    shapes.push({ at: a.key.at, ...shape });
  }
  return { keys: kept.map(p => p.key), shapes };
}

/* --- changes as whole curves --- */
// Keys selected, by curve, at their times as written.
export type Picked = Map<string, number[]>;
// `colours`: its values are colours, which are not moved up and down.
// Their time runs from `low`, 0 unless it is an input's, to `length`.
// `loop`: what it goes round, where loops are kept smooth (loops.ts): `keys` are then those edits are reckoned from, whose
// stretches at the end of the loop are automatic, and the curve is drawn as `drawnKeys` has it.
export interface CurveKeys { id: string; keys: Key[]; length: number; low?: number; colours?: boolean; loop?: Loop | null }
export const drawnKeys = (c: CurveKeys): Key[] => (c.loop ? seamed(c.keys, c.loop) : c.keys);
// `scale`: the keys first taken to so many times as far from a moment of each curve's own time.
export type CurveOp =
  | { kind: 'move'; picked: Picked; by: number; dv: number; scale?: { times: number; pivots: Map<string, number> } }
  | { kind: 'ease'; changes: ({ id: string; at: number; ease: Ease } & Shape)[] }
  | { kind: 'value'; id: string; at: number; v: number[] }
  | { kind: 'add'; id: string; at: number; v: number[]; ease: Ease }
  | { kind: 'remove'; picked: Picked };
// The curves a change makes, those it changes only, and the control points it changed along the way.
export interface Applied { after: Map<string, Key[]>; shapes: ({ id: string; at: number } & Shape)[] }
export function applied(curves: CurveKeys[], op: CurveOp): Applied {
  const made = changed(curves, op);
  // What the native side makes of the loops among them.
  for (const [id, keys] of made.after) {
    const c = curves.find(x => x.id === id)!;
    if (c.loop) made.after.set(id, kept(c.keys, keys, c.loop));
  }
  return made;
}
// The keys picked that close a loop, which stay at its end and move in value alone, the first key of theirs with them.
export function stillOf(curves: CurveKeys[], picked: Picked): Map<string, number> {
  const out = new Map<string, number>();
  for (const [id, at] of picked) {
    const c = curves.find(x => x.id === id), end = c?.loop && isClosed(c.keys, c.loop) ? c.keys.at(-1)!.at : null;
    if (end !== null && at.some(a => near(a, end))) out.set(id, end);
  }
  return out;
}
function changed(curves: CurveKeys[], op: CurveOp): Applied {
  const after = new Map<string, Key[]>(), shapes: Applied['shapes'] = [], still = op.kind === 'move' ? stillOf(curves, op.picked) : null;
  const of = (id: string) => after.get(id) ?? curves.find(x => x.id === id)?.keys ?? null;
  switch (op.kind) {
    case 'move':
      for (const c of curves) {
        const at = op.picked.get(c.id);
        if (!at?.length) continue;
        const m = movedKeys(c.keys, at, op.by, op.dv, c.length, c.colours, c.low, still!.get(c.id) ?? null, op.scale && { times: op.scale.times, pivot: op.scale.pivots.get(c.id) ?? 0 });
        after.set(c.id, m.keys);
        m.shapes.forEach(b => shapes.push({ id: c.id, ...b }));
      }
      break;
    case 'ease':
      for (const e of op.changes) {
        const keys = of(e.id);
        if (!keys) continue;
        after.set(e.id, keys.map(k => (near(k.at, e.at) ? easedKey(k, e.ease, e) : k)));
      }
      break;
    case 'value': {
      const keys = of(op.id);
      if (keys) after.set(op.id, keys.map(k => (near(k.at, op.at) ? { ...k, v: [...op.v] } : k)));
      break;
    }
    case 'add': {
      const keys = of(op.id);
      if (!keys) break;
      // Put into a stretch with handles, it cuts them in two and goes on as the curve does there (sceneedit.cpp SetKey).
      const i = cutAt(keys, op.at), halves = i >= 0 ? cut(keys, i, op.at) : null;
      const list = (halves ? keys.map((k, n) => (n === i ? easedKey(k, 'bezier', { handles: halves[0] }) : k)) : keys).filter(k => !near(k.at, op.at));
      const made: Key = { at: op.at, v: [...op.v], ease: op.ease, bezier: [] };
      list.push(halves ? easedKey(made, 'bezier', { handles: halves[1] }) : made);
      after.set(op.id, list.sort((a, b) => a.at - b.at));
      break;
    }
    case 'remove':
      for (const [id, at] of op.picked) {
        const keys = of(id);
        if (keys) after.set(id, keys.filter(k => !at.some(a => near(a, k.at))));
      }
      break;
  }
  return { after, shapes };
}

/* --- the room values take --- */
// The lowest and highest the curves reach, their handles' control points with them (the curve stays within them);
// only of the keys picked where `picked` says. Null where there is nothing.
export function spanOf(curves: CurveKeys[], picked?: Picked): [number, number] | null {
  let lo = Infinity, hi = -Infinity;
  const take = (v: number) => {
    if (!Number.isFinite(v)) return;
    lo = Math.min(lo, v);
    hi = Math.max(hi, v);
  };
  for (const c of curves) {
    const at = picked?.get(c.id);
    if (picked && !at?.length) continue;
    const keys = drawnKeys(c), width = Math.max(1, ...keys.map(k => k.v.length));
    keys.forEach((k, i) => {
      if (at && !at.some(a => near(a, k.at))) return;
      for (let n = 0; n < width; n++) {
        take(comp(k, n));
        if (c.colours) continue;
        const h = handlesOf(keys, i, n);
        if (h.in) take(h.in.v);
        if (h.out) take(h.out.v);
      }
    });
  }
  return lo <= hi ? [lo, hi] : null;
}
// A span shown with room above and below it, a flat one opened out around its value.
export function fitted(span: [number, number] | null, margin = 0.1): { lo: number; hi: number } {
  if (!span) return { lo: 0, hi: 1 };
  let [lo, hi] = span;
  if (hi - lo < 1e-9) {
    const pad = Math.max(1, Math.abs(lo) * 0.1);
    return { lo: lo - pad, hi: hi + pad };
  }
  const pad = (hi - lo) * margin;
  lo -= pad;
  hi += pad;
  return { lo, hi };
}
// What shows opened up to take these values in, with room beyond them as `fitted` leaves; unchanged where it has them all.
export function including(shown: { lo: number; hi: number }, values: number[], margin = 0.1): { lo: number; hi: number } {
  const least = Math.min(...values), most = Math.max(...values), lo = Math.min(shown.lo, least), hi = Math.max(shown.hi, most), room = (hi - lo) * margin;
  return { lo: lo < shown.lo ? lo - room : lo, hi: hi > shown.hi ? hi + room : hi };
}
// Lines across the values every so much, as many as leave at least `room` pixels between them.
export function gridStep(span: number, pixels: number, room = 28): number {
  if (!(span > 0) || !(pixels > 0)) return 1;
  const least = (span / pixels) * room, ten = 10 ** Math.floor(Math.log10(least));
  for (const m of [1, 2, 5, 10]) if (m * ten >= least) return m * ten;
  return 10 * ten;
}

// The value of a curve's keys at their own time t, of component c.
export const curveAt = (keys: Key[], t: number, c = 0) => keysAt(keys, t)[c] ?? 0;
