// Where things are on the stage. The native side reports bounds in the picture's pixels; the
// stage shows the picture scaled by k = stage width / picture width. Panels are placed by an
// anchor (one of nine points of their display), a margin from the display's edges, and an offset
// in percent of the display. A turned panel turns about the point of its box its anchor holds
// (boxview.cpp), which therefore stays where the anchor and offsets put it.
import { pv } from '../preview';
import { instOf, stackIndex } from '../store';
import type { Adjustment, Bound } from '../types';

export const ANCHORS = ['top-left', 'top', 'top-right', 'left', 'center', 'right', 'bottom-left', 'bottom', 'bottom-right'];

export interface Rect {
  left: number;
  top: number;
  width: number;
  height: number;
}

export const clamp = (v: number, a: number, b: number) => Math.min(b, Math.max(a, v));
export const decimals = (step: number) => {
  const s = String(step), i = s.indexOf('.');
  return i < 0 ? 0 : s.length - i - 1;
};
export const roundTo = (v: number, step: number) => +(Math.round(v / step) * step).toFixed(decimals(step));
// How finely a panel's size (percent of its display's height) is set by a corner of its box: a tenth
// of a percent, about a pixel of its height on a 1080-line display, so that a resize follows the
// pointer rather than jumping between sizes. The size settings step by the same (skin.cpp kOffers).
export const SIZE_STEP = 0.1;
export const signed = (v: number, d = 1) => (v > 0 ? '+' : v < 0 ? '−' : '') + Math.abs(+v).toFixed(d);

export function adjustment(instId: string | null, key: string): Adjustment | null {
  const inst = instOf(instId);
  if (!inst || !inst.parts) return null;
  for (const p of inst.parts) for (const a of p.adjustments) if (a.key === key) return a;
  return null;
}
export const valueOf = (instId: string | null, key: string) => adjustment(instId, key)?.value ?? '';

// Whether `pk` is a plugin's part its program still places itself (types.ts Part.auto).
export const placedByProgram = (instId: string | null, pk: string) =>
  instId === 'wallpaper' && !!instOf(instId)?.parts?.find(p => p.key === pk)?.auto;
// What a part placed by its program says once it is moved or sized: all of its placement at once,
// as it stands -- the anchor it is held by, its offsets read off where it is, its height -- under
// what the move itself sets. A part is placed by the theme only with all four (app/src/library.cpp).
export function wholePlacement(instId: string, pk: string, g: Geometry, set: Record<string, string>): Record<string, string> {
  if (!placedByProgram(instId, pk)) return set;
  const shown = shownOffset(g);
  return {
    [pk + '.anchor']: ANCHORS[g.row * 3 + g.col],
    [pk + '.offset-x']: String(clamp(roundTo(shown.ox, g.step), -100, 100)),
    [pk + '.offset-y']: String(clamp(roundTo(shown.oy, g.step), -100, 100)),
    [pk + '.size']: String(clamp(roundTo((g.r.height / g.H) * 100, SIZE_STEP), 2, 200)),
    ...set,
  };
}

// Spanning with components on every display, an instance is drawn once per display: the marks
// follow the copy last clicked.
export function boundOf(instId: string, key: string, screen: number): Bound | undefined {
  const all = pv.bounds.filter(b => b.instance === instId && b.key === key);
  return all.find(b => b.screen === screen) || all[0];
}
export const copiesOf = (instId: string, key: string) => pv.bounds.filter(b => b.instance === instId && b.key === key).length;
export const panelBounds = (instId: string) => pv.bounds.filter(b => b.instance === instId && !b.key.includes('.'));
export const rectOf = (b: { left: number; top: number; right: number; bottom: number }, k: number): Rect =>
  ({ left: b.left * k, top: b.top * k, width: (b.right - b.left) * k, height: (b.bottom - b.top) * k });
export function unionOf(bs: Bound[]) {
  return bs.reduce((u, b) => ({ left: Math.min(u.left, b.left), top: Math.min(u.top, b.top), right: Math.max(u.right, b.right), bottom: Math.max(u.bottom, b.bottom) }),
    { left: Infinity, top: Infinity, right: -Infinity, bottom: -Infinity });
}

// The display a mark is placed on, in the stage's pixels: one of the wall's when spanning, else all of it.
export function frameOf(b: Bound | undefined, k: number, stage: { width: number; height: number }): Rect {
  const s = b && b.instance !== 'wallpaper' ? pv.screens[b.screen] : undefined;
  return s ? { left: s.left * k, top: s.top * k, width: (s.right - s.left) * k, height: (s.bottom - s.top) * k } : { left: 0, top: 0, width: stage.width, height: stage.height };
}

export interface Geometry {
  f: Rect;          // the panel's display
  W: number;
  H: number;
  M: number;        // the margin, in stage pixels
  col: number;      // the anchor's column and row
  row: number;
  r: Rect;          // the panel: all it covers, turned or not
  // A turned panel's box as if it were not turned, which turned `turn` degrees clockwise about its
  // own middle is the panel as drawn (Bound.frame, rotate); `r` itself, and 0, for one not turned.
  fr: Rect;
  turn: number;
  ox: number;       // its offsets, in percent
  oy: number;
  bx: number;       // the anchor point
  by: number;
  rx: number;       // the panel's point held at the anchor, where it is drawn (holdAt)
  ry: number;
  // The points of its box it would be held by at each column and row, as if not turned: for a turned
  // panel, holdAt turns them with the box.
  hx: number[];
  hy: number[];
  // How finely a gesture on the stage sets offsets and sizes, in percent: a tenth of a percent, or a
  // hundredth on a stage large enough that a tenth is more than a pixel of it (a zoomed stage).
  step: number;
  // A plugin's part (types.ts Part.page) rather than a panel: a character taller than the display
  // and running off its bottom edge is what one is made for, so it is not centred on the display
  // when it is larger, it may be sized past it, and its offsets go to ±100 (plugin.h).
  part: boolean;
}

// How far a box's offsets go, in percent: a panel's ±50, a plugin's part's ±100.
export const offsetLimit = (g: Geometry) => (g.part ? 100 : 50);

export function geometry(instId: string, pk: string, k: number, stage: { width: number; height: number }, screen: number, step = 0.1): Geometry | null {
  const b = boundOf(instId, pk, screen);
  if (!b || !instOf(instId)) return null;
  const f = frameOf(b, k, stage), r = rectOf(b, k), W = f.width, H = f.height;
  const turn = b.rotate && b.frame ? b.rotate : 0;
  const fr = turn ? rectOf({ left: b.frame![0], top: b.frame![1], right: b.frame![2], bottom: b.frame![3] }, k) : r;
  const anchor = valueOf(instId, pk + '.anchor');
  let idx = Math.max(0, ANCHORS.indexOf(anchor));
  // A plugin's part its program places itself has no anchor yet: it is held by the one nearest its
  // middle, as a drag would put it, and its offsets are read off where it is (shownOffset).
  if (instId === 'wallpaper' && anchor === '') {
    const fx = r.left + r.width / 2 - f.left, fy = r.top + r.height / 2 - f.top;
    idx = (fy < H / 3 ? 0 : fy < (H * 2) / 3 ? 1 : 2) * 3 + (fx < W / 3 ? 0 : fx < (W * 2) / 3 ? 1 : 2);
  }
  const col = idx % 3, row = Math.floor(idx / 3);
  const part = instId === 'wallpaper' && !!instOf(instId)?.parts?.find(p => p.key === pk)?.page;
  const M = (+valueOf(instId, pk + '.margin') || 0) / 100 * Math.min(W, H);
  const hx = b.hold ? b.hold.slice(0, 3).map(v => v * k) : [fr.left, fr.left + fr.width / 2, fr.left + fr.width];
  const hy = b.hold ? b.hold.slice(3, 6).map(v => v * k) : [fr.top, fr.top + fr.height / 2, fr.top + fr.height];
  const g: Geometry = {
    f, W, H, M, col, row, r, fr, turn, hx, hy, part, step,
    ox: +valueOf(instId, pk + '.offset-x') || 0,
    oy: +valueOf(instId, pk + '.offset-y') || 0,
    bx: f.left + [M, W / 2, W - M][col],
    by: f.top + [M, H / 2, H - M][row],
    rx: 0,
    ry: 0,
  };
  const held = holdAt(g, col, row);
  g.rx = held.x;
  g.ry = held.y;
  return g;
}

// How finely a gesture sets offsets and sizes on a stage `width` by `height` pixels (Geometry.step).
export const stepFor = (width: number, height: number) => (Math.max(width, height) > 1000 ? 0.01 : 0.1);
// How finely offsets are set that keep a point of a panel where it is while it is resized or turned:
// a hundredth of a percent, under a pixel of any display, so that the point does not wander.
export const KEEP_STEP = 0.01;
// A value rounded down or up to a step, as a number of that many decimals.
const floorTo = (v: number, step: number) => roundTo(Math.floor(v / step + 1e-6) * step, step);
const ceilTo = (v: number, step: number) => roundTo(Math.ceil(v / step - 1e-6) * step, step);

// Where the point a panel would be held by at a column and row is on the stage: for a turned panel,
// the point of its box as if not turned, turned with the box about its middle.
export function holdAt(g: Geometry, col: number, row: number) {
  const x = g.hx[col], y = g.hy[row];
  return g.turn ? turnPoint(x, y, g.fr.left + g.fr.width / 2, g.fr.top + g.fr.height / 2, g.turn) : { x, y };
}

const anchorX = (g: Geometry, col: number) => g.f.left + [g.M, g.W / 2, g.W - g.M][col];
const anchorY = (g: Geometry, row: number) => g.f.top + [g.M, g.H / 2, g.H - g.M][row];

// A panel may hang past the edges of its display, cut off there as the logon screen cuts it, but
// at least this much of its box stays on the display in each direction, so it is never lost and
// can always be grabbed back. The native side keeps the same rule (skinview.h kPanelStaysOn), so
// the stage shows where the logon screen will put a panel.
export const STAYS_ON = 0.25;

// Where the near edge (left or top) of a box `size` long may lie on a display that starts at
// `start` and is `length` long: from three quarters of the box before the start to a quarter of
// it before the end. A box at least as long as the display is centred on it, unless `centres` is
// false (a plugin's part: Geometry.part).
export function edgeRange(size: number, start: number, length: number, centres = true): [number, number] {
  if (centres && size >= length) {
    const mid = start + (length - size) / 2;
    return [mid, mid];
  }
  return [start - (1 - STAYS_ON) * size, start + length - STAYS_ON * size];
}

// Whether part of a panel's box is past its display's edges, so not on the stage's picture.
export function hangsOff(g: Geometry) {
  const { f, r } = g, e = 0.5;
  return r.left < f.left - e || r.top < f.top - e || r.left + r.width > f.left + f.width + e || r.top + r.height > f.top + f.height + e;
}

// How far a panel's offsets may go, in percent, when it is placed by the given column and row:
// as far as keeps a quarter of its box on its display, within the offsets' own ±50. The native
// side stops a panel there in any case (skinview.cpp), so past these an offset would change
// nothing on the screen.
export function offsetLimits(g: Geometry, col = g.col, row = g.row) {
  const { f, W, H, r } = g;
  const bx = anchorX(g, col), by = anchorY(g, row);
  // Where the box's left and top edges may go, and how far each is from the point it is held by.
  const [l0, l1] = edgeRange(r.width, f.left, W, !g.part), [t0, t1] = edgeRange(r.height, f.top, H, !g.part);
  const held = holdAt(g, col, row), left = held.x - r.left, above = held.y - r.top, n = offsetLimit(g);
  const span = (lo: number, hi: number): [number, number] => {
    if (hi - lo < 1e-9) {
      const mid = clamp(roundTo(lo, g.step), -n, n);  // larger than the display: centred
      return [mid, mid];
    }
    const a = clamp(ceilTo(lo, g.step), -n, n), b = clamp(floorTo(hi, g.step), -n, n);
    return [a, Math.max(a, b)];
  };
  const [x0, x1] = span(((l0 + left - bx) / W) * 100, ((l1 + left - bx) / W) * 100);
  const [y0, y1] = span(((t0 + above - by) / H) * 100, ((t1 + above - by) / H) * 100);
  return { x0, x1, y0, y1 };
}

// The offsets the panel is shown at: the stored ones, unless keeping a quarter of it on its display
// stops it short of them (an older setting, or a theme made on a display of another shape). The
// picture's pixels are whole, so within a pixel and a half the stored values are taken as exact.
export function shownOffset(g: Geometry) {
  const vx = ((g.rx - g.bx) / g.W) * 100, vy = ((g.ry - g.by) / g.H) * 100;
  return {
    ox: Math.abs(g.rx - g.bx - (g.ox / 100) * g.W) <= 1.5 ? g.ox : roundTo(vx, g.step),
    oy: Math.abs(g.ry - g.by - (g.oy / 100) * g.H) <= 1.5 ? g.oy : roundTo(vy, g.step),
  };
}

// A line the moving panel has snapped to, in the stage's pixels.
export interface SnapLine {
  x1: number;
  y1: number;
  x2: number;
  y2: number;
}

const SNAP = 6;  // how near, in stage pixels, a panel has to come to a line to snap to it

// Where a panel dragged by (dx, dy) lands, said the way the sliders say it: the nearest of the
// nine anchors and an offset from it. It may go past the display's edges until only a quarter of
// its box is left on (edgeRange). Unless `free`, it snaps when the point it would be held by comes
// near an anchor's line (the offset is then exactly zero, which puts that point on the anchor, not
// the middle of its box), when an edge comes near the display's edge -- so an edge stops flush
// with it first, and dragging on carries it past -- or when an edge or its middle comes near
// another panel's.
export function placeDragged(g: Geometry, dx: number, dy: number, opt: { free?: boolean; others?: Rect[] } = {}) {
  const { f, W, H, r } = g;
  const [l0, l1] = edgeRange(r.width, f.left, W, !g.part), [t0, t1] = edgeRange(r.height, f.top, H, !g.part);
  const keepX = (d: number) => clamp(d, l0 - r.left, l1 - r.left);
  const keepY = (d: number) => clamp(d, t0 - r.top, t1 - r.top);
  dx = keepX(dx);
  dy = keepY(dy);
  const lines: SnapLine[] = [];
  if (!opt.free) {
    // Pairs of where a point of the panel is before the drag and the line it may snap to.
    const xs: [number, number][] = [[r.left, f.left], [r.left + r.width, f.left + W]];
    const ys: [number, number][] = [[r.top, f.top], [r.top + r.height, f.top + H]];
    for (let i = 0; i < 3; i++) {
      xs.push([holdAt(g, i, g.row).x, anchorX(g, i)]);
      ys.push([holdAt(g, g.col, i).y, anchorY(g, i)]);
    }
    for (const o of opt.others || []) {
      for (const at of [o.left, o.left + o.width / 2, o.left + o.width])
        for (const p of [r.left, r.left + r.width / 2, r.left + r.width]) xs.push([p, at]);
      for (const at of [o.top, o.top + o.height / 2, o.top + o.height])
        for (const p of [r.top, r.top + r.height / 2, r.top + r.height]) ys.push([p, at]);
    }
    const nearest = (pairs: [number, number][], d: number) => {
      let best: { by: number; at: number } | null = null;
      for (const [p, at] of pairs) {
        const by = at - (p + d);
        if (Math.abs(by) < SNAP && (!best || Math.abs(by) < Math.abs(best.by))) best = { by, at };
      }
      return best;
    };
    const sx = nearest(xs, dx), sy = nearest(ys, dy);
    if (sx) {
      dx = keepX(dx + sx.by);
      lines.push({ x1: sx.at, y1: f.top, x2: sx.at, y2: f.top + H });
    }
    if (sy) {
      dy = keepY(dy + sy.by);
      lines.push({ x1: f.left, y1: sy.at, x2: f.left + W, y2: sy.at });
    }
  }
  const L0 = r.left + dx, T0 = r.top + dy, fx = L0 + r.width / 2 - f.left, fy = T0 + r.height / 2 - f.top;
  const col = fx < W / 3 ? 0 : fx < (W * 2) / 3 ? 1 : 2, row = fy < H / 3 ? 0 : fy < (H * 2) / 3 ? 1 : 2;
  const bx = anchorX(g, col), by = anchorY(g, row);
  // Held at another anchor, a turned panel turns about another point of its box; that point is
  // where it is drawn now, so held there it is drawn where it is.
  const held = holdAt(g, col, row), rx = held.x + dx, ry = held.y + dy;
  // On the same anchor, the offset moves by exactly what the pointer did.
  const shown = shownOffset(g);
  let ox = col === g.col ? shown.ox + (dx / W) * 100 : ((rx - bx) / W) * 100;
  let oy = row === g.row ? shown.oy + (dy / H) * 100 : ((ry - by) / H) * 100;
  if (Math.abs(rx - bx) < 0.5) ox = 0;
  if (Math.abs(ry - by) < 0.5) oy = 0;
  const lim = offsetLimits(g, col, row);
  ox = clamp(roundTo(ox, g.step), lim.x0, lim.x1);
  oy = clamp(roundTo(oy, g.step), lim.y0, lim.y1);
  return { anchor: ANCHORS[row * 3 + col], ox, oy, col, row, bx, by, rx, ry, left: L0, top: T0, lines };
}

// Where a panel is, as the panel beside the stage says it: its middle, in percent of its
// display's width and height from the left and top edges, and how far that can go with a quarter
// of the box still on the display (below 0 or above 100 when the panel hangs past an edge). The
// middle is the point the panel is held by when it is centred (the
// middle of its lines without a marker that hangs beside them, such as AM/PM), so a clock
// snapped to the display's middle reads 50. It is reckoned from the stored offsets, not the
// picture's whole pixels, so a value typed in reads back as typed.
function middle(g: Geometry) {
  const s = shownOffset(g), m = holdAt(g, 1, 1);
  return { x: g.bx + (s.ox / 100) * g.W + (m.x - g.rx), y: g.by + (s.oy / 100) * g.H + (m.y - g.ry) };
}
export function centreOf(g: Geometry) {
  const { f, W, H, r } = g, m = middle(g), held = holdAt(g, 1, 1);
  // From where the box's near edge may go (edgeRange) and how far the middle is from that edge.
  const span = ([e0, e1]: [number, number], before: number, start: number, size: number): [number, number] => {
    if (e1 - e0 < 1e-9) return [50, 50];  // larger than the display: centred
    const lo = ((e0 + before - start) / size) * 100, hi = ((e1 + before - start) / size) * 100;
    return [ceilTo(lo, g.step), floorTo(hi, g.step)];
  };
  const [x0, x1] = span(edgeRange(r.width, f.left, W, !g.part), held.x - r.left, f.left, W);
  const [y0, y1] = span(edgeRange(r.height, f.top, H, !g.part), held.y - r.top, f.top, H);
  return { x: roundTo(((m.x - f.left) / W) * 100, g.step), y: roundTo(((m.y - f.top) / H) * 100, g.step), x0, x1, y0, y1 };
}
// Where the middle is after the panel has been moved by (dx, dy), or scaled about a point.
export function middleMoved(g: Geometry, dx: number, dy: number, scale = 1, about?: { x: number; y: number }) {
  const o = about ?? { x: 0, y: 0 }, m = holdAt(g, 1, 1);
  const x = o.x + (m.x - o.x) * scale + dx, y = o.y + (m.y - o.y) * scale + dy;
  return { x: ((x - g.f.left) / g.W) * 100, y: ((y - g.f.top) / g.H) * 100 };
}
// The anchor and offsets that put the middle of a panel's box at (x, y) percent of its display,
// either left as it is when null: the anchor follows the position, as it does for a drag.
export function placeCentre(g: Geometry, x: number | null, y: number | null) {
  const { f, W, H } = g, m = middle(g);
  const dx = x == null ? 0 : f.left + (x / 100) * W - m.x;
  const dy = y == null ? 0 : f.top + (y / 100) * H - m.y;
  return placeDragged(g, dx, dy, { free: true });
}

// A point turned `deg` degrees clockwise about (cx, cy), on the stage, whose y runs down.
export function turnPoint(x: number, y: number, cx: number, cy: number, deg: number) {
  if (!deg) return { x, y };
  const a = (deg * Math.PI) / 180, c = Math.cos(a), s = Math.sin(a);
  return { x: cx + (x - cx) * c - (y - cy) * s, y: cy + (x - cx) * s + (y - cy) * c };
}
// Where a corner of a panel's box ('nw', 'ne', 'sw', 'se') is on the stage, turned as the panel is.
export function cornerOf(g: Geometry, name: string) {
  const { fr } = g;
  return turnPoint(name.includes('w') ? fr.left : fr.left + fr.width, name.includes('n') ? fr.top : fr.top + fr.height,
    fr.left + fr.width / 2, fr.top + fr.height / 2, g.turn);
}
// A panel resized from a corner of its box grows away from the opposite corner, which stays where
// it is -- turned with the panel, where it is turned. The native side scales a panel about the point
// it is held by, so the offsets move that point to where scaling about the corner takes it.
export function fixedCorner(g: Geometry, handle: string) {
  return cornerOf(g, (handle.includes('n') ? 's' : 'n') + (handle.includes('w') ? 'e' : 'w'));
}
// The smallest and largest scales about a point `o` that keep a quarter of all the panel covers on
// its display in each direction (edgeRange), and it shorter than the display, which would centre it.
// The point itself may be past an edge: shrinking towards it could then take the box off the display.
export function scaleRange(g: Geometry, o: { x: number; y: number }): [number, number] {
  const { f, W, H, r } = g;
  let least = 0, most = Infinity;
  // That c1 * s + c0 stays at or above 0.
  const keep = (c1: number, c0: number) => {
    if (c1 > 0) least = Math.max(least, -c0 / c1);
    else if (c1 < 0) most = Math.min(most, -c0 / c1);
  };
  // Along one direction: what it covers runs from `lo`, `n` long, and is scaled about `at`, so its
  // near edge goes to at + (lo - at) * s; `start` and `length` are the display's.
  const along = (lo: number, n: number, at: number, start: number, length: number) => {
    if (!n) return;
    if (!g.part) most = Math.min(most, length / n);
    keep(lo - at + (1 - STAYS_ON) * n, at - start);  // a quarter of it past the display's start
    keep(-(lo - at + STAYS_ON * n), start + length - at);  // and before its end
  };
  along(r.left, r.width, o.x, f.left, W);
  along(r.top, r.height, o.y, f.top, H);
  return [least, most];
}
export function offsetsScaledAbout(g: Geometry, o: { x: number; y: number }, scale: number) {
  const shown = shownOffset(g);
  const hx = o.x + (g.rx - o.x) * scale, hy = o.y + (g.ry - o.y) * scale;
  const n = offsetLimit(g);
  return { ox: clamp(roundTo(shown.ox + ((hx - g.rx) / g.W) * 100, KEEP_STEP), -n, n), oy: clamp(roundTo(shown.oy + ((hy - g.ry) / g.H) * 100, KEEP_STEP), -n, n) };
}
// The offsets that keep a panel's middle where it is as it is turned to `turn` degrees. It turns
// about the point its anchor holds, so that point goes round the middle by the change of turn and
// the offsets follow it; a panel held by its middle keeps its offsets.
export function offsetsTurnedTo(g: Geometry, turn: number) {
  const mx = g.fr.left + g.fr.width / 2, my = g.fr.top + g.fr.height / 2;
  const p = turnPoint(g.rx, g.ry, mx, my, turn - g.turn), shown = shownOffset(g), n = offsetLimit(g);
  if (Math.hypot(p.x - g.rx, p.y - g.ry) < 1e-3) return shown;
  return { ox: clamp(roundTo(shown.ox + ((p.x - g.rx) / g.W) * 100, KEEP_STEP), -n, n), oy: clamp(roundTo(shown.oy + ((p.y - g.ry) / g.H) * 100, KEEP_STEP), -n, n) };
}

// What is under a point of the stage: of the components there, the one drawn over the others
// (store.ts stackIndex), and of its panels and texts the smallest; a scene's layers and a plugin's
// parts, which are drawn under every component, only where no component is, the smallest first.
// Bounds are whole boxes, also where a panel hangs past its display's edge; on a wall of displays,
// the part past the edge is not on the next display, so a point there does not hit it.
export function hitTest(x: number, y: number, k: number, keep: (b: Bound) => boolean = () => true): Bound | null {
  return hitsAt(x, y, k, keep)[0] ?? null;
}

// Every bound under a point of the stage, in that order: the one hitTest gives first, then the rest
// of the one drawn over the others, then those of the component under it, and so on down to the
// wallpaper's layers.
export function hitsAt(x: number, y: number, k: number, keep: (b: Bound) => boolean = () => true): Bound[] {
  if (!k) return [];
  const px = x / k, py = y / k, pad = 4 / k;
  const found: { b: Bound; area: number; level: number }[] = [];
  for (const b of pv.bounds) {
    if (!keep(b)) continue;
    // A turned panel is under the point only inside its turned box: the point turned back about the
    // box's middle is inside the box as if it were not turned.
    const box = b.rotate && b.frame ? { left: b.frame[0], top: b.frame[1], right: b.frame[2], bottom: b.frame[3] } : b;
    const q = b.rotate && b.frame ? turnPoint(px, py, (box.left + box.right) / 2, (box.top + box.bottom) / 2, -b.rotate) : { x: px, y: py };
    if (q.x < box.left - pad || q.x > box.right + pad || q.y < box.top - pad || q.y > box.bottom + pad) continue;
    const s = b.instance !== 'wallpaper' && pv.screens.length > 1 ? pv.screens[b.screen] : undefined;
    if (s && (px < s.left || px > s.right || py < s.top || py > s.bottom)) continue;
    found.push({ b, area: (box.right - box.left) * (box.bottom - box.top), level: b.instance === 'wallpaper' ? -1 : stackIndex(b.instance) });
  }
  // Stable: of two alike, the earlier stays first, as hitTest picked before.
  return found.sort((a, c) => c.level - a.level || a.area - c.area).map(f => f.b);
}
