// The geometry of dragging a layer of the project's picture on the stage: what a click picks of what is under
// it, and the lines a box or an edge is drawn to. Places are in pixels of the stage.
import type { ProjectScene, SceneLayer } from '../types';

export interface Point { x: number; y: number }
export interface Span { left: number; top: number; right: number; bottom: number }
export interface Line { x1: number; y1: number; x2: number; y2: number }
export type Quad = [Point, Point, Point, Point];  // a layer's own top left, top right, bottom right, bottom left

export const quadOf = (c: number[], width: number, height: number): Quad => [0, 2, 4, 6].map(i => ({ x: c[i] * width, y: c[i + 1] * height })) as Quad;
export function spanOf(points: Point[]): Span {
  const xs = points.map(p => p.x), ys = points.map(p => p.y);
  return { left: Math.min(...xs), top: Math.min(...ys), right: Math.max(...xs), bottom: Math.max(...ys) };
}
export const mix = (a: Point, b: Point, t = 0.5): Point => ({ x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t });

// Where a point is in a layer's box: 0 to 1 across and down it while it is inside. Null for a box without an area.
export function within(q: Quad, p: Point): Point | null {
  const ux = q[1].x - q[0].x, uy = q[1].y - q[0].y, vx = q[3].x - q[0].x, vy = q[3].y - q[0].y, det = ux * vy - uy * vx;
  if (Math.abs(det) < 1e-6) return null;
  const x = p.x - q[0].x, y = p.y - q[0].y;
  return { x: (x * vy - y * vx) / det, y: (y * ux - x * uy) / det };
}
export const inside = (q: Quad, p: Point) => {
  const at = within(q, p);
  return !!at && at.x >= 0 && at.x <= 1 && at.y >= 0 && at.y <= 1;
};
export const pointAt = (q: Quad, u: number, v: number): Point => ({ x: q[0].x + (q[1].x - q[0].x) * u + (q[3].x - q[0].x) * v, y: q[0].y + (q[1].y - q[0].y) * u + (q[3].y - q[0].y) * v });

/* --- picking --- */
// What a click on `layers`, the topmost first, picks, one of each: a group as a whole, unless it was gone into:
// then what is directly in it. Outside the group gone into, what is picked is as if it had not been.
export function picks(scene: ProjectScene, layers: string[], inGroup: string | null, ground: string | undefined): string[] {
  const paths = new Map<string, SceneLayer[]>();
  const walk = (list: SceneLayer[], path: SceneLayer[]) => list.forEach(l => {
    paths.set(l.id, [...path, l]);
    if (l.layers) walk(l.layers, [...path, l]);
  });
  walk(scene.layers, []);
  const out: string[] = [];
  for (const id of layers) {
    const path = paths.get(id);
    if (!path || id === ground) continue;
    const at = inGroup ? path.findIndex(l => l.id === inGroup) : -1;
    const pick = path[at + 1]?.id ?? path[path.length - 1].id;
    if (!out.includes(pick)) out.push(pick);
  }
  return out;
}

/* --- snapping --- */
// The nearest line to one of `edges`, no farther than `reach`: how far to move to be on it, and which.
function nearest(edges: number[], lines: number[], reach: number): { by: number; line: number } | null {
  let best: { by: number; line: number } | null = null;
  for (const line of lines)
    for (const e of edges) if (Math.abs(line - e) <= reach && (!best || Math.abs(line - e) < Math.abs(best.by))) best = { by: line - e, line };
  return best;
}
const acrossOf = (s: Span) => [s.left, (s.left + s.right) / 2, s.right], downOf = (s: Span) => [s.top, (s.top + s.bottom) / 2, s.bottom];

// A box drawn to the sides and middles of `others`, the stage among them: how much farther it goes, and the lines
// it is on then, as long as what they join.
export function snapBox(box: Span, others: Span[], reach: number): { dx: number; dy: number; lines: Line[] } {
  const x = nearest(acrossOf(box), others.flatMap(acrossOf), reach), y = nearest(downOf(box), others.flatMap(downOf), reach);
  const dx = x?.by ?? 0, dy = y?.by ?? 0, lines: Line[] = [];
  const on = (v: number, list: number[]) => list.some(n => Math.abs(n - v) < 0.5);
  if (x) {
    const met = others.filter(o => on(x.line, acrossOf(o)));
    lines.push({ x1: x.line, x2: x.line, y1: Math.min(box.top + dy, ...met.map(o => o.top)), y2: Math.max(box.bottom + dy, ...met.map(o => o.bottom)) });
  }
  if (y) {
    const met = others.filter(o => on(y.line, downOf(o)));
    lines.push({ y1: y.line, y2: y.line, x1: Math.min(box.left + dx, ...met.map(o => o.left)), x2: Math.max(box.right + dx, ...met.map(o => o.right)) });
  }
  return { dx, dy, lines };
}
// The same for one point of a box that is sized, across, down or both.
export function snapPoint(p: Point, across: boolean, down: boolean, others: Span[], reach: number): { dx: number; dy: number; lines: Line[] } {
  const x = across ? nearest([p.x], others.flatMap(acrossOf), reach) : null, y = down ? nearest([p.y], others.flatMap(downOf), reach) : null;
  const all = spanOf(others.flatMap(o => [{ x: o.left, y: o.top }, { x: o.right, y: o.bottom }])), lines: Line[] = [];
  if (x) lines.push({ x1: x.line, x2: x.line, y1: all.top, y2: all.bottom });
  if (y) lines.push({ y1: y.line, y2: y.line, x1: all.left, x2: all.right });
  return { dx: x?.by ?? 0, dy: y?.by ?? 0, lines };
}
