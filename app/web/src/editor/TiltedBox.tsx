// The box round a tilted panel on the stage: the four sides of the box drawn flat, as they are seen, and the
// marks it is held by where they are seen. The marks themselves face the viewer and keep their size, as those of
// a box that is not tilted (Canvas.tsx).
import type { CSSProperties } from 'react';
import type { Tilt } from '../tilt';
import { middleOf, pointOn, quadOf, type Rect } from './geometry';

// How far the knob that turns the panel is from the middle of the box's upper side, the way the panel goes on
// up from there.
const STEM = 28;
const KNOB = 5;
const HANDLE = 4;

type Point = { x: number; y: number };

// A quadrilateral with each side `by` further out, as wide a margin on the stage all round, however much smaller
// the far side of the panel is seen.
function outset(quad: Point[], m: Point, by: number): Point[] {
  const sides = quad.map((p, i) => {
    const q = quad[(i + 1) % 4], d = Math.hypot(q.x - p.x, q.y - p.y) || 1;
    let nx = (q.y - p.y) / d, ny = (p.x - q.x) / d;
    if ((m.x - p.x) * nx + (m.y - p.y) * ny > 0) [nx, ny] = [-nx, -ny];
    return { nx, ny, at: p.x * nx + p.y * ny + by };
  });
  // Each corner is where the side before it and the one after it cross.
  return quad.map((p, i) => {
    const a = sides[(i + 3) % 4], b = sides[i], det = a.nx * b.ny - a.ny * b.nx;
    return Math.abs(det) < 1e-3 ? p : { x: (a.at * b.ny - b.at * a.ny) / det, y: (a.nx * b.at - b.nx * a.at) / det };
  });
}

const place = (p: Point, half: number): CSSProperties => ({ left: p.x - half, top: p.y - half, right: 'auto', bottom: 'auto' });
const written = (points: Point[]) => points.map(p => `${p.x.toFixed(2)},${p.y.toFixed(2)}`).join(' ');

// Where a panel's reflection goes, its corners as geometry.ts mirrorQuad gives them, with its far ones to lay it by.
export function ReflectionBox({ quad, held }: { quad: Point[]; held: boolean }) {
  return (
    <div className="tilted sel mirror">
      <svg className="marks">
        <polygon className="under" points={written(quad)} />
        <polygon points={written(quad)} />
      </svg>
      {held && [quad[3], quad[2]].map((p, i) => <span key={i} data-handle={'far-' + i} className="handle lay" style={place(p, KNOB)} />)}
    </div>
  );
}

// `r`, turned `turn` degrees and seen at `tilt`, with `pad` round it, or round another box that goes with it, `of`; `names` the corners and sides to hold it
// by, `lay` when a corner held is dragged on its own (Canvas.tsx startCorner), `knob` the hint of the one that
// turns it. `cursor` gives the pointer's shape over a handle that moves along a direction, in degrees.
export function TiltedBox({ r, of, turn, tilt, pad, kind, names = [], lay, knob, cursor }: {
  r: Rect; of?: Rect; turn: number; tilt: Tilt; pad: number;
  kind: 'sel' | 'hov';
  names?: string[];
  lay?: boolean;
  knob?: string;
  cursor?: (degrees: number) => string;
}) {
  const m = middleOf(r), quad = outset(quadOf(r, turn, tilt, of), m, pad), [nw, ne, se, sw] = quad;
  const on = (x: number, y: number) => pointOn(r, turn, tilt, x, y);
  const way = (p: Point, from: Point) => Math.atan2(p.y - from.y, p.x - from.x);
  // Beyond the middle of a side, the way the panel goes on there.
  const beyond = (x: number, y: number, dx: number, dy: number, by: number) => {
    const p = on(x, y), a = way(on(x + dx, y + dy), p);
    return { x: p.x + Math.cos(a) * by, y: p.y + Math.sin(a) * by };
  };
  const at: Record<string, Point> = {
    nw, ne, se, sw, n: beyond(m.x, r.top, 0, -1, pad), e: beyond(r.left + r.width, m.y, 1, 0, pad),
    s: beyond(m.x, r.top + r.height, 0, 1, pad), w: beyond(r.left, m.y, -1, 0, pad),
  };
  const end = beyond(m.x, r.top, 0, -1, pad + STEM);
  const points = written(quad);
  return (
    <div className={`tilted ${kind}`}>
      <svg className="marks">
        <polygon className="under" points={points} />
        <polygon points={points} />
        {knob && <line className="under" x1={at.n.x} y1={at.n.y} x2={end.x} y2={end.y} />}
        {knob && <line x1={at.n.x} y1={at.n.y} x2={end.x} y2={end.y} />}
      </svg>
      {names.map(name => (
        <span key={name} data-handle={lay ? 'lay-' + name : name} className={lay ? 'handle lay' : 'handle'}
          style={{ ...place(at[name], lay ? KNOB : HANDLE), cursor: lay ? undefined : cursor?.((way(at[name], m) * 180) / Math.PI) }} />
      ))}
      {knob && <span data-handle="turn" className="handle turn" title={knob} style={place(end, KNOB)} />}
    </div>
  );
}
