// The curve editor's model, as plain data (CurveCanvas.tsx draws it): each ease of the scene format as the cubic it is
// between two keys, the handles a key shows on either side, what a handle dragged makes of the curve, keys moved in
// time and value with their handles kept as they lay, and the room the values take.
//
// A key's ease shapes the way from it to the next (common/src/scenegraph.cpp Ease01): every ease but a step is a cubic
// from (0,0) to (1,1) of that stretch, the time across and the change of value up, through two control points; a
// `bezier` ease writes them (`x1 y1 x2 y2`, the x within 0 to 1, the y within -10 to 10). The control points are a
// key's handles: the first the out-handle of the key the stretch starts from, the second the in-handle of the key it
// ends at. A stretch between two keys of the same value is flat whatever its control points say: their heights are
// parts of a change of nothing.
import { keysAt, slope, type Key } from './sheet';
import { KEY_APART, type Ease } from './tracks';

export type Bezier = [number, number, number, number];
export interface Point { t: number; v: number }
// How far a control point may go above or below its stretch, as the reader takes it.
export const MOST_Y = 10;
const THIRD = 1 / 3;
const clamp = (x: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, x));
const comp = (k: Key, c: number) => k.v[c] ?? k.v[0] ?? 0;

/* --- eases as cubics --- */
// The control points of the stretch from key i to the next, for component c of the value; null for a step, which
// holds and then jumps, and after the last key. An automatic ease is the cubic Hermite curve the reader works out,
// which with its control points a third of the way in from either end is exactly a cubic of this kind.
export function bezierOf(keys: Key[], i: number, c = 0): Bezier | null {
  const k = keys[i], n = keys[i + 1];
  if (!k || !n) return null;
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
// The four points of the stretch from key i to the next, in the keys' own time and value; null where it is a step.
export function stretchOf(keys: Key[], i: number, c = 0): [Point, Point, Point, Point] | null {
  const b = bezierOf(keys, i, c);
  if (!b) return null;
  const a = keys[i], n = keys[i + 1], dt = n.at - a.at, va = comp(a, c), dv = comp(n, c) - va;
  return [{ t: a.at, v: va }, { t: a.at + b[0] * dt, v: va + b[1] * dv }, { t: a.at + b[2] * dt, v: va + b[3] * dv }, { t: n.at, v: comp(n, c) }];
}
// Key i's handles: `in` from the stretch that comes to it, `out` from the one that leaves it; null where there is none.
export function handlesOf(keys: Key[], i: number, c = 0): { in: Point | null; out: Point | null } {
  return { in: i > 0 ? stretchOf(keys, i - 1, c)?.[2] ?? null : null, out: stretchOf(keys, i, c)?.[1] ?? null };
}

/* --- how steep a handle is --- */
// How fast the value goes as it leaves key i (`out`) or comes to it (`in`), in value a unit of time: a handle's slope.
// Infinite where a handle stands upright, null where there is no handle.
export function speedOf(keys: Key[], i: number, side: 'in' | 'out', c = 0): number | null {
  const s = side === 'out' ? i : i - 1, b = s >= 0 ? bezierOf(keys, s, c) : null;
  if (!b) return null;
  const dt = keys[s + 1].at - keys[s].at, dv = comp(keys[s + 1], c) - comp(keys[s], c);
  const rise = (side === 'out' ? b[1] : 1 - b[3]) * dv, run = (side === 'out' ? b[0] : 1 - b[2]) * dt;
  if (run > 1e-12) return rise / run;
  return rise > 0 ? Infinity : rise < 0 ? -Infinity : 0;
}
// How far across its stretch a handle reaches, 0 to 1: its influence.
export function influenceOf(keys: Key[], i: number, side: 'in' | 'out', c = 0): number | null {
  const b = side === 'out' ? bezierOf(keys, i, c) : i > 0 ? bezierOf(keys, i - 1, c) : null;
  return b ? (side === 'out' ? b[0] : 1 - b[2]) : null;
}
// Whether the stretch on that side of key i is flat, where a handle has no height to change.
export function flatOn(keys: Key[], i: number, side: 'in' | 'out', c = 0): boolean {
  const s = side === 'out' ? i : i - 1;
  return !keys[s] || !keys[s + 1] || comp(keys[s + 1], c) === comp(keys[s], c);
}
// Whether key i's two handles lie on one line through it, so that the curve has no corner there: a key with handles
// on both sides whose slopes are the same, to within what writing the numbers rounds away.
export function isAligned(keys: Key[], i: number, c = 0): boolean {
  const a = speedOf(keys, i, 'in', c), b = speedOf(keys, i, 'out', c);
  if (a === null || b === null) return false;
  if (!Number.isFinite(a) || !Number.isFinite(b)) return a === b;
  const steep = (s: number) => Math.abs((comp(keys[s + 1], c) - comp(keys[s], c)) / Math.max(1e-12, keys[s + 1].at - keys[s].at));
  return Math.abs(a - b) <= 0.01 * Math.max(Math.abs(a), Math.abs(b)) + 1e-4 * Math.max(steep(i - 1), steep(i)) + 1e-12;
}

/* --- handles changed --- */
// The control points a stretch is to have, by the index of the key it starts from.
export interface EaseChange { i: number; bezier: Bezier }
// The height of a control point for the value `v` it is to have on a stretch from `from` changing by `dv`; as it was
// (`was`) where the stretch is flat.
const heightFor = (v: number, from: number, dv: number, was: number) => (dv !== 0 ? clamp((v - from) / dv, -MOST_Y, MOST_Y) : was);
// `steep * across`, nothing where `across` is nothing (an upright handle times no time).
const times = (steep: number, across: number) => (across === 0 ? 0 : steep * across);
const finite = (b: Bezier, was: Bezier): Bezier => b.map((n, k) => (Number.isFinite(n) ? n : was[k])) as Bezier;

// Key i's handle on `side` dragged to `to` (its own time and value, component c): no farther across than the stretch,
// no higher than the reader takes. With `together`, the handle on its other side turns with it to stay on one line
// through the key, as long as it was; without, only this one moves (the handles are broken apart).
export function handleMoved(keys: Key[], i: number, side: 'in' | 'out', to: Point, c: number, together: boolean): EaseChange[] {
  const out: EaseChange[] = [], key = keys[i], vk = comp(key, c);
  if (side === 'out') {
    const b = bezierOf(keys, i, c);
    if (!b) return out;
    const n = keys[i + 1], dt = n.at - key.at, dv = comp(n, c) - vk;
    const x1 = clamp((to.t - key.at) / dt, 0, 1), y1 = heightFor(to.v, vk, dv, b[1]);
    out.push({ i, bezier: finite([x1, y1, b[2], b[3]], b) });
    const p = i > 0 ? bezierOf(keys, i - 1, c) : null;
    if (together && p) {
      const before = keys[i - 1], dtp = key.at - before.at, dvp = vk - comp(before, c), back = (1 - p[2]) * dtp;
      const steep = x1 * dt > 1e-12 ? (y1 * dv) / (x1 * dt) : y1 * dv > 0 ? Infinity : y1 * dv < 0 ? -Infinity : 0;
      out.push({ i: i - 1, bezier: finite([p[0], p[1], p[2], heightFor(vk - times(steep, back), comp(before, c), dvp, p[3])], p) });
    }
  } else {
    const b = i > 0 ? bezierOf(keys, i - 1, c) : null;
    if (!b) return out;
    const before = keys[i - 1], dt = key.at - before.at, vb = comp(before, c), dv = vk - vb;
    const x2 = clamp((to.t - before.at) / dt, 0, 1), y2 = heightFor(to.v, vb, dv, b[3]);
    out.push({ i: i - 1, bezier: finite([b[0], b[1], x2, y2], b) });
    const n = bezierOf(keys, i, c);
    if (together && n) {
      const next = keys[i + 1], dtn = next.at - key.at, dvn = comp(next, c) - vk, on = n[0] * dtn;
      const run = (1 - x2) * dt, rise = (1 - y2) * dv;
      const steep = run > 1e-12 ? rise / run : rise > 0 ? Infinity : rise < 0 ? -Infinity : 0;
      out.push({ i, bezier: finite([n[0], heightFor(vk + times(steep, on), vk, dvn, n[1]), n[2], n[3]], n) });
    }
  }
  return out;
}
// Key i's handle on `side` given an influence (0 to 1) and a speed (value a unit of time), as typed.
export function sideSet(keys: Key[], i: number, side: 'in' | 'out', c: number, set: { influence?: number; speed?: number }): EaseChange | null {
  const s = side === 'out' ? i : i - 1, b = s >= 0 ? bezierOf(keys, s, c) : null;
  if (!b) return null;
  const dt = keys[s + 1].at - keys[s].at, dv = comp(keys[s + 1], c) - comp(keys[s], c);
  const influence = clamp(set.influence ?? influenceOf(keys, i, side, c)!, 0, 1);
  const was = speedOf(keys, i, side, c)!, speed = set.speed ?? (Number.isFinite(was) ? was : 0);
  const height = dv !== 0 ? clamp((speed * influence * dt) / dv, -MOST_Y, MOST_Y) : side === 'out' ? b[1] : 1 - b[3];
  return { i: s, bezier: side === 'out' ? [influence, height, b[2], b[3]] : [b[0], b[1], 1 - influence, 1 - height] };
}
// Key i's in-handle turned onto the line of its out-handle (or, at the last key, nothing to line up with).
export function aligned(keys: Key[], i: number, c = 0): EaseChange[] {
  const h = handlesOf(keys, i, c);
  if (!h.in || !h.out) return [];
  return handleMoved(keys, i, 'out', h.out, c, true).filter(e => e.i === i - 1);
}
// Control points as the format writes them.
export const bezierText = (b: Bezier) => b.map(n => String(+n.toFixed(5))).join(' ');

/* --- keys moved --- */
// Keys of a curve after a change, and the stretches whose control points changed with it: by the time of the key each
// starts from.
export interface Moved { keys: Key[]; beziers: { at: number; bezier: Bezier }[] }
const near = (a: number, b: number) => Math.abs(a - b) < KEY_APART;

// The keys at `at` (as written) moved by `by` in time and `dv` in value (not a colour's), kept within 0..length; one
// landing where one stays takes its place (app/src/sceneedit.cpp MoveKeys). A stretch with control points of its own
// whose keys were neighbours before as after keeps its handles as long and as high as they were, from their keys, as
// keys are moved in an animation program, rather than stretching them with it; within what the format takes.
export function movedKeys(keys: Key[], at: number[], by: number, dv: number, length: number, colour = false, low = 0): Moved {
  const moving = keys.map(k => at.some(a => near(a, k.at)));
  const placed = keys.map((k, was) => ({
    was,
    moved: moving[was],
    key: moving[was] ? { ...k, at: clamp(k.at + by, low, length), v: colour ? k.v : k.v.map(x => x + dv) } : k,
  }));
  const landed = placed.filter(p => p.moved).map(p => p.key.at);
  const kept = placed.filter(p => p.moved || !landed.some(a => near(a, p.key.at))).sort((a, b) => a.key.at - b.key.at || a.was - b.was);
  const beziers: Moved['beziers'] = [];
  for (let j = 0; j + 1 < kept.length; j++) {
    const a = kept[j], b = kept[j + 1];
    if (a.key.ease !== 'bezier' || !(a.moved || b.moved) || b.was !== a.was + 1) continue;
    const from = bezierOf(keys, a.was)!, dt = keys[b.was].at - keys[a.was].at, dt2 = b.key.at - a.key.at;
    const dv0 = comp(keys[b.was], 0) - comp(keys[a.was], 0), dv2 = comp(b.key, 0) - comp(a.key, 0);
    if (!(dt2 > 0)) continue;
    const high = (y: number, end: number) => (dv0 !== 0 && dv2 !== 0 ? clamp(end + ((y - end) * dv0) / dv2, -MOST_Y, MOST_Y) : y);
    const next: Bezier = [clamp((from[0] * dt) / dt2, 0, 1), high(from[1], 0), clamp(1 - ((1 - from[2]) * dt) / dt2, 0, 1), high(from[3], 1)];
    if (next.every((n, k) => Math.abs(n - from[k]) < 1e-6)) continue;
    a.key = { ...a.key, bezier: next };
    beziers.push({ at: a.key.at, bezier: next });
  }
  return { keys: kept.map(p => p.key), beziers };
}

/* --- changes as whole curves --- */
// Keys selected, by curve, at their times as written.
export type Picked = Map<string, number[]>;
// `colours`: its values are colours, which are not moved up and down.
// Their time runs from `low`, 0 unless it is an input's, to `length`.
export interface CurveKeys { id: string; keys: Key[]; length: number; low?: number; colours?: boolean }
export type CurveOp =
  | { kind: 'move'; picked: Picked; by: number; dv: number }
  | { kind: 'ease'; changes: { id: string; at: number; ease: Ease; bezier?: Bezier }[] }
  | { kind: 'value'; id: string; at: number; v: number[] }
  | { kind: 'add'; id: string; at: number; v: number[]; ease: Ease }
  | { kind: 'remove'; picked: Picked };
// The curves a change makes, those it changes only, and the control points it changed along the way.
export interface Applied { after: Map<string, Key[]>; beziers: { id: string; at: number; bezier: Bezier }[] }
export function applied(curves: CurveKeys[], op: CurveOp): Applied {
  const after = new Map<string, Key[]>(), beziers: Applied['beziers'] = [];
  const of = (id: string) => after.get(id) ?? curves.find(x => x.id === id)?.keys ?? null;
  switch (op.kind) {
    case 'move':
      for (const c of curves) {
        const at = op.picked.get(c.id);
        if (!at?.length) continue;
        const m = movedKeys(c.keys, at, op.by, op.dv, c.length, c.colours, c.low);
        after.set(c.id, m.keys);
        m.beziers.forEach(b => beziers.push({ id: c.id, ...b }));
      }
      break;
    case 'ease':
      for (const e of op.changes) {
        const keys = of(e.id);
        if (!keys) continue;
        after.set(e.id, keys.map(k => (near(k.at, e.at) ? { ...k, ease: e.ease, bezier: e.ease === 'bezier' ? [...(e.bezier ?? k.bezier)] : [] } : k)));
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
      const list = keys.filter(k => !near(k.at, op.at));
      list.push({ at: op.at, v: [...op.v], ease: op.ease, bezier: [] });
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
  return { after, beziers };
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
    const width = Math.max(1, ...c.keys.map(k => k.v.length));
    c.keys.forEach((k, i) => {
      if (at && !at.some(a => near(a, k.at))) return;
      for (let n = 0; n < width; n++) {
        take(comp(k, n));
        if (c.colours) continue;
        const h = handlesOf(c.keys, i, n);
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
// Lines across the values every so much, as many as leave at least `room` pixels between them.
export function gridStep(span: number, pixels: number, room = 28): number {
  if (!(span > 0) || !(pixels > 0)) return 1;
  const least = (span / pixels) * room, ten = 10 ** Math.floor(Math.log10(least));
  for (const m of [1, 2, 5, 10]) if (m * ten >= least) return m * ten;
  return 10 * ten;
}

// The value of a curve's keys at their own time t, of component c.
export const curveAt = (keys: Key[], t: number, c = 0) => keysAt(keys, t)[c] ?? 0;
