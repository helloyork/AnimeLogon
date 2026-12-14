// How a tilted panel is seen (common/include/animelogon/tilt.h): drawn flat, then on a plane seen in
// perspective -- at two angles from an eye of its own in front of the middle of its box, as CSS's perspective()
// rotateX() rotateY() about that middle, or as its four corners lay it. Pure, so it can be tested.
//
// On the stage a tilted box is told by its box drawn flat, put where its middle is seen, its turn about that
// middle, and its Tilt: wherever it is moved, the three go with it unchanged, as its picture does.

export interface Point {
  x: number;
  y: number;
}

// The plane about one of its points: what lies (x, y) from it, drawn flat, is seen ((a x + b y) / w,
// (d x + e y) / w) from it, w = 1 + g x + h y, in the pixels everything else is told in (tilt.h Plane).
export interface Plane {
  a: number;
  b: number;
  d: number;
  e: number;
  g: number;
  h: number;
}
// A box's, about its middle.
export type Tilt = Plane;
export const FLAT: Plane = { a: 1, b: 0, d: 0, e: 1, g: 0, h: 0 };

// The eye's distance in em at a perspective of 1, the least perspective worked out, how many times the
// nearest of a box may be enlarged, and how near any of one laid by its corners may come, the point it is held
// by being at 1 (tilt.h kEye, kLeastPerspective, kMostEnlarged, kNearestDepth).
const EYE = 12;
const LEAST = 0.001;
const MOST = 3;
const NEAREST = 0.1;

// How far away what lies `v` from the point is, the point itself being at 1.
export const depthAt = (t: Plane, v: Point) => 1 + t.g * v.x + t.h * v.y;

// Where a point of the flat box is seen, both from its middle.
export function seen(t: Plane, v: Point): Point {
  const w = depthAt(t, v);
  return { x: (t.a * v.x + t.b * v.y) / w, y: (t.d * v.x + t.e * v.y) / w };
}

// The point of the flat box seen at `s`: the way back. Past where the plane runs out of sight, a point far off
// the way there.
export function flat(t: Plane, s: Point): Point {
  const a = t.a - s.x * t.g, b = t.b - s.x * t.h, c = t.d - s.y * t.g, d = t.e - s.y * t.h;
  const det = Math.max(1e-3 * Math.min(1, t.a * t.e - t.b * t.d), a * d - b * c);
  return { x: (s.x * d - b * s.y) / det, y: (a * s.y - c * s.x) / det };
}

// The same plane about another of its points, `v` from this one.
export function about(t: Plane, v: Point): Plane {
  const w = depthAt(t, v), s = seen(t, v);
  return { a: (t.a - s.x * t.g) / w, b: (t.b - s.x * t.h) / w, d: (t.d - s.y * t.g) / w, e: (t.e - s.y * t.h) / w, g: t.g / w, h: t.h / w };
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
export const scaled = (t: Tilt | null, by: number): Tilt | null => (t ? { ...t, g: t.g / by, h: t.h / by } : null);

// A plane `x` degrees about a level line, the top going away from the viewer when positive, after `y` about an
// upright one, the right going away, seen from `eye` in front of it.
export function angled(x: number, y: number, eye: number): Plane {
  const p = (x * Math.PI) / 180, q = (y * Math.PI) / 180, sa = Math.sin(p), ca = Math.cos(p), sb = Math.sin(q), cb = Math.cos(q);
  return { a: cb, b: 0, d: sa * sb, e: ca, g: (sb * ca) / eye, h: -sa / eye };
}

// How a panel is seen at these angles and perspective, its em and its box in the same pixels, the box turned
// `turn` degrees; null for one not tilted.
export function tiltOf(x: number, y: number, perspective: number, em: number, width: number, height: number, turn: number): Tilt | null {
  if (!x && !y) return null;
  const { g, h } = angled(x, y, 1), a = (turn * Math.PI) / 180;
  const across = (Math.abs(width * Math.cos(a)) + Math.abs(height * Math.sin(a))) / 2, down = (Math.abs(width * Math.sin(a)) + Math.abs(height * Math.cos(a))) / 2;
  const nearest = Math.abs(down * h) + Math.abs(across * g);
  return angled(x, y, Math.max((EYE * em) / Math.max(LEAST, perspective), (nearest * MOST) / (MOST - 1)));
}

/* --- laid by its corners --- */

// The plane on which the four points `from` of a flat box are seen at `to`, about the point `o` of the box, and
// where that point is seen; null where there is none a panel may lie on: one seen from behind or edge on, or with
// a corner nearer the eye than NEAREST.
export function laidOn(from: Point[], to: Point[], o: Point): { plane: Plane; at: Point } | null {
  // u (1 + g x + h y) = a x + b y + c, v (1 + g x + h y) = d x + e y + f, for a, b, c, d, e, f, g, h: lengths in
  // the box's own size, for the sums to be of a size.
  const size = Math.max(1, ...from.map(p => Math.hypot(p.x - o.x, p.y - o.y)));
  const rows: number[][] = [];
  from.forEach((p, i) => {
    const x = (p.x - o.x) / size, y = (p.y - o.y) / size, u = (to[i].x - o.x) / size, v = (to[i].y - o.y) / size;
    rows.push([x, y, 1, 0, 0, 0, -u * x, -u * y, u], [0, 0, 0, x, y, 1, -v * x, -v * y, v]);
  });
  for (let i = 0; i < 8; i++) {
    let best = i;
    for (let r = i + 1; r < 8; r++) if (Math.abs(rows[r][i]) > Math.abs(rows[best][i])) best = r;
    if (Math.abs(rows[best][i]) < 1e-9) return null;
    [rows[i], rows[best]] = [rows[best], rows[i]];
    for (let r = 0; r < 8; r++) {
      if (r === i) continue;
      const by = rows[r][i] / rows[i][i];
      for (let c = i; c < 9; c++) rows[r][c] -= by * rows[i][c];
    }
  }
  const [a, b, c, d, e, f, g, h] = rows.map((r, i) => r[8] / r[i]);
  const plane = { a: a - c * g, b: b - c * h, d: d - f * g, e: e - f * h, g: g / size, h: h / size };
  if (!(plane.a * plane.e - plane.b * plane.d > 1e-3) || from.some(p => depthAt(plane, { x: p.x - o.x, y: p.y - o.y }) < NEAREST)) return null;
  return { plane, at: { x: o.x + c * size, y: o.y + f * size } };
}

const digits = (v: number, n: number) => String(+v.toFixed(n) + 0);
// A plane about the point a panel is held by, as it is set (p1.plane): its g and h per em, `em` pixels long.
export const planeText = (t: Plane, em: number) =>
  [digits(t.a, 5), digits(t.b, 5), digits(t.d, 5), digits(t.e, 5), digits(t.g * em, 6), digits(t.h * em, 6)].join(' ');

// How a reflection lies (tilt.h Lie): what is `u` along the edge it is mirrored across, from its middle, and `d`
// beyond it goes to ((u + s d) / w, b d / w), w = 1 + c d.
export interface Lie {
  s: number;
  b: number;
  c: number;
}
// Where a panel's reflection is, drawn flat: the edge, `length` long along `along` from `from`; `outward` from
// it; how far the mirrored box goes there.
export interface Mirror {
  from: Point;
  along: Point;
  outward: Point;
  length: number;
  across: number;
  lie: Lie;
}
const ends = (m: Mirror) => [-m.length / 2, m.length / 2];
// The mirrored box's two far corners in the edge's own frame (u, d), from the start of the edge and from its end.
const farIn = (m: Mirror) => ends(m).map(u => {
  const { s, b, c } = m.lie, w = 1 + c * m.across;
  return { x: (u + s * m.across) / w, y: (b * m.across) / w };
});
const outOf = (m: Mirror, q: Point): Point => {
  const u = m.length / 2 + q.x;
  return { x: m.from.x + m.along.x * u + m.outward.x * q.y, y: m.from.y + m.along.y * u + m.outward.y * q.y };
};
// The mirrored box's corners, drawn flat: the edge's start and end, then its far corners at the end and the start.
export function mirrored(m: Mirror): Point[] {
  const [start, end] = ends(m), [a, b] = farIn(m);
  return [{ x: start, y: 0 }, { x: end, y: 0 }, b, a].map(q => outOf(m, q));
}
// How it lies once the far corner at the edge's start (0) or end (1) is at `p`, drawn flat: the edge stays, the
// far side keeps running alongside it, and the other far corner keeps to the line from its end of the edge it is
// on. Null where it would have no picture.
export function lieTo(m: Mirror, which: number, p: Point): Lie | null {
  const rel = { x: p.x - m.from.x, y: p.y - m.from.y };
  const at = { x: rel.x * m.along.x + rel.y * m.along.y - m.length / 2, y: rel.x * m.outward.x + rel.y * m.outward.y };
  if (at.y < 0.01 * m.across) return null;
  const other = farIn(m)[1 - which], from = ends(m)[1 - which];
  const x = from + ((other.x - from) * at.y) / other.y, [l, r] = which ? [x, at.x] : [at.x, x];
  const w = m.length / (r - l);
  if (!(w >= NEAREST && w <= 50)) return null;
  return { s: (((l + r) / 2) * w) / m.across, b: (at.y * w) / m.across, c: (w - 1) / m.across };
}
// As it is set (p1.reflection-plane): its c per em.
export const lieText = (l: Lie, em: number) => [digits(l.s, 5), digits(Math.max(0.001, l.b), 5), digits(l.c * em, 6)].join(' ');

/* --- sizes --- */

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

// The same as CSS, for an element drawn flat whose transform-origin is the box's middle; `length` writes one. A
// transform's numbers are per pixel of the page, which `length` may not be: how near each point is goes into
// its z, and perspective(), whose length can be written, sees it from there.
export function cssTilt(t: Tilt, length = (px: number) => `${px.toFixed(3)}px`) {
  const n = (v: number) => String(+v.toFixed(6) + 0), slope = Math.hypot(t.g, t.h), eye = slope ? 1 / slope : 0;
  const plane = `matrix3d(${n(t.a)}, ${n(t.d)}, ${n(-t.g * eye)}, 0, ${n(t.b)}, ${n(t.e)}, ${n(-t.h * eye)}, 0, 0, 0, 1, 0, 0, 0, 0, 1)`;
  return eye ? `perspective(${length(eye)}) ${plane}` : plane;
}
