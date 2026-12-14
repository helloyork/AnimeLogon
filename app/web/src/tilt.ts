// How a tilted panel is seen (common/include/animelogon/tilt.h): drawn flat, then from an eye of its own in
// front of the middle of its box, as CSS's perspective() rotateX() rotateY() about that middle. Pure, so it
// can be tested.
//
// On the stage a tilted box is told by its box drawn flat, put where its middle is seen, its turn about that
// middle, and its Tilt: wherever it is moved, the three go with it unchanged, as its picture does.

export interface Point {
  x: number;
  y: number;
}

// Degrees about a level line, the top going away from the viewer when positive, and about an upright one, the
// right going away; and how far the eye is, in the pixels everything else is told in.
export interface Tilt {
  x: number;
  y: number;
  eye: number;
}

// The eye's distance in em at a perspective of 1, the least perspective worked out, and how many times the
// nearest of a box may be enlarged (tilt.h kEye, kLeastPerspective, kMostEnlarged).
const EYE = 12;
const LEAST = 0.001;
const MOST = 3;

const sides = (t: Tilt) => {
  const a = (t.x * Math.PI) / 180, b = (t.y * Math.PI) / 180;
  return { sa: Math.sin(a), ca: Math.cos(a), sb: Math.sin(b), cb: Math.cos(b) };
};

// Where a point of the flat box is seen, both from its middle.
export function seen(t: Tilt, v: Point): Point {
  const { sa, ca, sb, cb } = sides(t), w = 1 + (v.x * sb * ca - v.y * sa) / t.eye;
  return { x: (v.x * cb) / w, y: (v.x * sa * sb + v.y * ca) / w };
}

// The point of the flat box seen at `s`: the way back. Past where the plane runs out of sight, a point far off
// the way there.
export function flat(t: Tilt, s: Point): Point {
  const { sa, ca, sb, cb } = sides(t);
  const a = cb - (s.x * sb * ca) / t.eye, b = (s.x * sa) / t.eye;
  const c = sa * sb - (s.y * sb * ca) / t.eye, d = ca + (s.y * sa) / t.eye, det = Math.max(1e-3, a * d - b * c);
  return { x: (s.x * d - b * s.y) / det, y: (a * s.y - c * s.x) / det };
}

// A point near the middle `m` of a box, of it drawn flat to where it is seen and back; itself of a box not
// tilted.
export function seenAbout(t: Tilt | null, m: Point, p: Point): Point {
  if (!t) return p;
  const s = seen(t, { x: p.x - m.x, y: p.y - m.y });
  return { x: m.x + s.x, y: m.y + s.y };
}
export function flatAbout(t: Tilt | null, m: Point, p: Point): Point {
  if (!t) return p;
  const f = flat(t, { x: p.x - m.x, y: p.y - m.y });
  return { x: m.x + f.x, y: m.y + f.y };
}

// A box's tilt once it is drawn `by` times as large.
export const scaled = (t: Tilt | null, by: number): Tilt | null => (t ? { ...t, eye: t.eye * by } : null);

// How a panel is seen at these angles and perspective, its em and its box in the same pixels, the box turned
// `turn` degrees; null for one not tilted.
export function tiltOf(x: number, y: number, perspective: number, em: number, width: number, height: number, turn: number): Tilt | null {
  if (!x && !y) return null;
  const { sa, ca, sb } = sides({ x, y, eye: 1 }), a = (turn * Math.PI) / 180;
  const w = (Math.abs(width * Math.cos(a)) + Math.abs(height * Math.sin(a))) / 2, h = (Math.abs(width * Math.sin(a)) + Math.abs(height * Math.cos(a))) / 2;
  const nearest = Math.abs(h * sa) + Math.abs(w * sb * ca);
  return { x, y, eye: Math.max((EYE * em) / Math.max(LEAST, perspective), (nearest * MOST) / (MOST - 1)) };
}

// How long a box `width` by `height`, turned `turn` degrees, is seen to be along its width (`across`) or its
// height, through its middle; and the way that runs.
export function seenAlong(t: Tilt | null, across: boolean, width: number, height: number, turn: number) {
  const a = ((turn + (across ? 0 : 90)) * Math.PI) / 180, half = (across ? width : height) / 2;
  const end = { x: Math.cos(a) * half, y: Math.sin(a) * half }, start = { x: -end.x, y: -end.y };
  const p = t ? seen(t, start) : start, q = t ? seen(t, end) : end, length = Math.hypot(q.x - p.x, q.y - p.y) || 1;
  return { length, x: (q.x - p.x) / length, y: (q.y - p.y) / length };
}

// How long such a box is along its width or height for it to be seen `length` long there, from `least` to `most`;
// `tilted` says how one so wide and tall is seen. The larger it is, the larger it is seen, so it is found by halves.
export function longAs(length: number, least: number, most: number, across: boolean, width: number, height: number, turn: number,
  tilted: (width: number, height: number) => Tilt | null) {
  let lo = least, hi = most;
  for (let i = 0; i < 40 && hi - lo > 1e-3; i++) {
    const mid = (lo + hi) / 2, w = across ? mid : width, h = across ? height : mid;
    if (seenAlong(tilted(w, h), across, w, h, turn).length < length) lo = mid;
    else hi = mid;
  }
  return (lo + hi) / 2;
}

// The same as CSS, for an element drawn flat whose transform-origin is the box's middle; `length` writes one.
export const cssTilt = (t: Tilt, length = (px: number) => `${px.toFixed(3)}px`) => `perspective(${length(t.eye)}) rotateX(${t.x}deg) rotateY(${t.y}deg)`;
