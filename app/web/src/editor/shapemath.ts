// The arithmetic of picking a shape's vertices on the stage and of what a drag of them does (shapepointer.ts), kept
// apart from the page so that it is tested by itself. Places of vertices are as the mesh has them (MeshMarks.tsx): x
// and y one after the other, as parts of the layer's box. A drag is said as the native side takes it
// (app/src/rigpaint.h, shapeDrag): about a place of the box, scaled and turned in the box's units, where its longer
// side is as long as on the stage, then moved.
import type { Point, Quad } from './scenesnap';

// Where each vertex is on the stage, through the layer's box there.
export function onStage(places: ArrayLike<number>, q: Quad): Float32Array {
  const ox = q[0].x, oy = q[0].y, ax = q[1].x - ox, ay = q[1].y - oy, dx = q[3].x - ox, dy = q[3].y - oy;
  const out = new Float32Array(places.length);
  for (let i = 0; i + 1 < places.length; i += 2) {
    out[i] = ox + ax * places[i] + dx * places[i + 1];
    out[i + 1] = oy + ay * places[i] + dy * places[i + 1];
  }
  return out;
}

// The vertex nearest to `p` within `reach` pixels, or -1.
export function nearestVertex(stage: ArrayLike<number>, p: Point, reach: number): number {
  let best = -1, least = reach * reach;
  for (let v = 0; v * 2 + 1 < stage.length; v++) {
    const d = (stage[v * 2] - p.x) ** 2 + (stage[v * 2 + 1] - p.y) ** 2;
    if (d <= least) [best, least] = [v, d];
  }
  return best;
}

// The vertices inside the rectangle with corners `a` and `b`.
export function inRect(stage: ArrayLike<number>, a: Point, b: Point): number[] {
  const left = Math.min(a.x, b.x), right = Math.max(a.x, b.x), top = Math.min(a.y, b.y), bottom = Math.max(a.y, b.y), out: number[] = [];
  for (let v = 0; v * 2 + 1 < stage.length; v++) {
    const x = stage[v * 2], y = stage[v * 2 + 1];
    if (x >= left && x <= right && y >= top && y <= bottom) out.push(v);
  }
  return out;
}

// Those picked after a pick of `now`: in place of those there were, with them (Shift) or without them (Alt).
export type Picking = 'replace' | 'add' | 'remove';
export function combine(was: number[], now: number[], how: Picking): number[] {
  const set = new Set(how === 'replace' ? [] : was);
  for (const v of now) {
    if (how === 'remove') set.delete(v);
    else set.add(v);
  }
  return [...set].sort((a, b) => a - b);
}

// The rectangle round the vertices picked, on the stage; null for none.
export function spanOfPicked(stage: ArrayLike<number>, picked: number[]): { left: number; top: number; right: number; bottom: number } | null {
  let left = Infinity, top = Infinity, right = -Infinity, bottom = -Infinity;
  for (const v of picked) {
    if (v * 2 + 1 >= stage.length) continue;
    const x = stage[v * 2], y = stage[v * 2 + 1];
    left = Math.min(left, x), right = Math.max(right, x), top = Math.min(top, y), bottom = Math.max(bottom, y);
  }
  return left <= right ? { left, top, right, bottom } : null;
}

// What a drag does to the vertices picked, from `from` to `to` (places of the box): moved by as much; scaled about
// `about` as far as `from` comes to lie at `to`, alike across and down with `uniform`; or turned about it as far as the
// line from it to `from` turns to that to `to`, clockwise as seen. `units`: the box's sides, the longer as long as any.
export type DragKind = 'move' | 'scale' | 'turn';
export interface Dragged { move: [number, number]; scale: [number, number]; turn: number }
const LEAST = 1e-4;
export function dragOf(kind: DragKind, about: Point, from: Point, to: Point, units: { width: number; height: number }, uniform = false): Dragged {
  const out: Dragged = { move: [0, 0], scale: [1, 1], turn: 0 };
  if (kind === 'move') {
    out.move = [to.x - from.x, to.y - from.y];
    return out;
  }
  // In units, where a turn is a turn whatever the box's shape.
  const ax = (from.x - about.x) * units.width, ay = (from.y - about.y) * units.height;
  const bx = (to.x - about.x) * units.width, by = (to.y - about.y) * units.height;
  if (kind === 'turn') {
    if (Math.hypot(ax, ay) < LEAST * units.width || Math.hypot(bx, by) < LEAST * units.width) return out;
    const turn = ((Math.atan2(by, bx) - Math.atan2(ay, ax)) * 180) / Math.PI;
    out.turn = ((turn + 540) % 360) - 180;
    return out;
  }
  if (uniform) {
    const was = Math.hypot(ax, ay), now = Math.hypot(bx, by), k = was > LEAST * units.width ? now / was : 1;
    out.scale = [k, k];
    return out;
  }
  out.scale = [Math.abs(ax) > LEAST * units.width ? bx / ax : 1, Math.abs(ay) > LEAST * units.height ? by / ay : 1];
  return out;
}

// The edit of the native side for a drag.
export const dragEdit = (shape: string, vertices: number[], about: Point, d: Dragged) =>
  ({ do: 'shapeDrag', shape, vertices, about: [round(about.x), round(about.y)], move: [round(d.move[0]), round(d.move[1])], scale: [round(d.scale[0]), round(d.scale[1])], turn: round(d.turn) });
const round = (v: number) => +v.toFixed(6);
