// Where things are on the stage. The native side reports bounds in the picture's pixels; the
// stage shows the picture scaled by k = stage width / picture width. Panels are placed by an
// anchor (one of nine points of their display), a margin from the display's edges, and an offset
// in percent of the display: across, of its width, or of its height once the panel is pinned to its
// anchor (p1.pin), so that panels pinned to one corner stand as far apart whatever the display's shape. A turned panel turns about the point of its box its anchor holds
// (boxview.cpp), which therefore stays where the anchor and offsets put it.
import { pv } from '../preview';
import { instOf, stackIndex } from '../store';
import { about, FLAT, flatAbout, laidOn, lieText, lieTo, longAs, mirrored, planeText, seenAbout, seenAlong, tiltOf, type Mirror, type Point, type Tilt } from '../tilt';
import type { Adjustment, Bound } from '../types';
import { edgeRange as edgeOf, largestAlong, OFFSET_LIMIT, scaleLimits, STAYS_ON, type Kind } from './keepon';

export { STAYS_ON };

// What a box on the stage is, for the rules it is placed by (keepon.ts).
const kindOf = (g: Geometry): Kind => (g.part ? 'part' : g.big ? 'large' : 'panel');
// Where the near edge of the panel's box `size` long may lie along a display from `start`, `length` long.
export const edgeRange = (g: Geometry, size: number, start: number, length: number) => edgeOf(size, start, length, kindOf(g), g.px);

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

// A panel's box as it is drawn, before it is turned about its middle and tilted (tilt.ts): of one turned or
// tilted its frame, put where its middle is seen.
export function boxOf(b: Bound) {
  if (!b.frame) return b;
  const [left, top, right, bottom] = b.frame, { x, y } = movedIn(b);
  return { left: left + x, top: top + y, right: right + x, bottom: bottom + y };
}
// How far the middle of a tilted panel is seen from where it is drawn flat.
const movedIn = (b: Bound) => ({ x: b.tilt?.[8] ?? 0, y: b.tilt?.[9] ?? 0 });
// The same with the plate behind the panel taken in: the box whose corners lay it on a plane.
export function aroundOf(b: Bound, k: number): Rect {
  if (!b.around) return rectOf(boxOf(b), k);
  const [left, top, right, bottom] = b.around, { x, y } = movedIn(b);
  return rectOf({ left: left + x, top: top + y, right: right + x, bottom: bottom + y }, k);
}
export const tiltIn = (b: Bound, k: number): Tilt | null =>
  (b.tilt ? { a: b.tilt[0], b: b.tilt[1], d: b.tilt[2], e: b.tilt[3], g: b.tilt[4] / k, h: b.tilt[5] / k } : null);
// Where a panel's reflection is on the stage, drawn flat as its box is (boxOf); none when it has none.
export function mirrorIn(b: Bound, k: number): Mirror | null {
  if (!b.mirror) return null;
  const [x, y, ax, ay, ox, oy, length, across, s, lb, c] = b.mirror, m = movedIn(b);
  return { from: { x: (x + m.x) * k, y: (y + m.y) * k }, along: { x: ax, y: ay }, outward: { x: ox, y: oy }, length: length * k, across: across * k, lie: { s, b: lb, c: c / k } };
}
export const middleOf = (r: Rect) => ({ x: r.left + r.width / 2, y: r.top + r.height / 2 });

// The display a mark is placed on, in the stage's pixels: one of the wall's when spanning, else all of it.
export function frameOf(b: Bound | undefined, k: number, stage: { width: number; height: number }): Rect {
  const s = b && b.instance !== 'wallpaper' ? pv.screens[b.screen] : undefined;
  return s ? { left: s.left * k, top: s.top * k, width: (s.right - s.left) * k, height: (s.bottom - s.top) * k } : { left: 0, top: 0, width: stage.width, height: stage.height };
}

// Whether a panel's corners, or its reflection's far ones, lay it on a plane.
export const isLaid = (instId: string, pk: string) => !['', 'none'].includes(valueOf(instId, pk + '.plane'));
export const isReflectionLaid = (instId: string, pk: string) => !['', 'none'].includes(valueOf(instId, pk + '.reflection-plane'));

export interface Geometry {
  f: Rect;          // the panel's display
  W: number;
  H: number;
  M: number;        // the margin, in stage pixels
  margin: number;   // and as it is set, in percent (marginOf)
  // Whether it is pinned to its anchor (p1.pin), which then stays as it is wherever the panel goes; and
  // the length on the stage its offset across is a share of (acrossOf).
  pin: boolean;
  A: number;
  col: number;      // the anchor's column and row
  row: number;
  r: Rect;          // the panel: all it covers, turned or not
  // A turned panel's box as if it were not turned, which turned `turn` degrees clockwise about its
  // own middle is the panel as drawn (Bound.frame, rotate); `r` itself, and 0, for one not turned.
  // A tilted panel's is its box drawn flat, put where its middle is seen, and `tilt` how it is seen.
  fr: Rect;
  around: Rect;  // the same with the plate behind it (aroundOf)
  turn: number;
  tilt: Tilt | null;
  // Whether its corners lay it on a plane (p1.plane), which is then told about the point it is held by: what moves
  // that point in the box sets the plane too (laidAt). Its em, and where its reflection is, drawn flat as `fr`.
  laid: boolean;
  em: number;
  mirror: Mirror | null;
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
  // A format 2 component's panel, which may be up to LARGEST times its display (keepon.ts); a format 1
  // panel keeps within its display's width.
  big: boolean;
  // How far its offsets go, in percent: a format 1 panel's ±50, a format 2 panel's ±OFFSET_LIMIT, a
  // plugin's part's ±100.
  limit: number;
  // The stage's pixels to one of the picture's (k), within which a box is as long as its display.
  px: number;
}

// What a panel's margin, and its offset across, are shares of on a display: the shorter side and the width, or
// the height for both once it is pinned (skinview.cpp PanelMargin, PanelPoint).
const marginOf = (margin: number, pin: boolean, W: number, H: number) => (margin / 100) * (pin ? H : Math.min(W, H));
const acrossOf = (pin: boolean, W: number, H: number) => (pin ? H : W);
export const isPinned = (instId: string, pk: string) => valueOf(instId, pk + '.pin') === 'true';

// How far a box's offsets go, in percent (Geometry.limit).
export const offsetLimit = (g: Geometry) => g.limit;

export function geometry(instId: string, pk: string, k: number, stage: { width: number; height: number }, screen: number, step = 0.1): Geometry | null {
  const b = boundOf(instId, pk, screen);
  if (!b || !instOf(instId)) return null;
  const f = frameOf(b, k, stage), r = rectOf(b, k), W = f.width, H = f.height;
  const turn = b.rotate && b.frame ? b.rotate : 0, tilt = tiltIn(b, k);
  const fr = turn || tilt ? rectOf(boxOf(b), k) : r;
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
  const owner = instId !== 'wallpaper' ? instOf(instId) : undefined;
  const big = !part && !!owner && 'format2' in owner && !!owner.format2;
  const pin = isPinned(instId, pk), margin = +valueOf(instId, pk + '.margin') || 0, M = marginOf(margin, pin, W, H);
  const hx = b.hold ? b.hold.slice(0, 3).map(v => (v + movedIn(b).x) * k) : [fr.left, fr.left + fr.width / 2, fr.left + fr.width];
  const hy = b.hold ? b.hold.slice(3, 6).map(v => (v + movedIn(b).y) * k) : [fr.top, fr.top + fr.height / 2, fr.top + fr.height];
  const g: Geometry = {
    f, W, H, M, margin, pin, A: acrossOf(pin, W, H), col, row, r, fr, around: aroundOf(b, k), turn, tilt, hx, hy, part, step, big,
    laid: isLaid(instId, pk),
    em: b.em ? b.em * k : ((+valueOf(instId, pk + '.size') || 10) / 100) * H,
    mirror: mirrorIn(b, k),
    limit: part ? 100 : big ? OFFSET_LIMIT : 50,
    px: k,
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

// Where a point of a panel's box as it is drawn is on the stage: turned with the box about its middle to
// `turn` degrees, and seen at `tilt`.
export function pointOn(r: Rect, turn: number, tilt: Tilt | null, x: number, y: number) {
  const m = middleOf(r);
  return seenAbout(tilt, m, turnPoint(x, y, m.x, m.y, turn));
}
const placed = (g: Geometry, x: number, y: number, turn = g.turn, tilt = g.tilt) => pointOn(g.fr, turn, tilt, x, y);
// Where the point a panel would be held by at a column and row is on the stage: for a turned or tilted panel,
// the point of its box as it is drawn, turned and tilted with the box. (Tilted, it is moved so that the point it
// is held by stays where it would be drawn flat: held by another, so that that one does.)
export function holdAt(g: Geometry, col: number, row: number) {
  return placed(g, g.hx[col], g.hy[row]);
}

const anchorX = (g: Geometry, col: number) => g.f.left + [g.M, g.W / 2, g.W - g.M][col];
const anchorY = (g: Geometry, row: number) => g.f.top + [g.M, g.H / 2, g.H - g.M][row];

// Whether part of a panel's box is past its display's edges, so not on the stage's picture.
export function hangsOff(g: Geometry) {
  const { f, r } = g, e = 0.5;
  return r.left < f.left - e || r.top < f.top - e || r.left + r.width > f.left + f.width + e || r.top + r.height > f.top + f.height + e;
}

// How far a panel's offsets may go, in percent, when it is placed by the given column and row:
// as far as keeps a quarter of it on its display (edgeRange), within the offsets' own limit. The
// native side stops a panel there in any case (skinview.cpp), so past these an offset would change
// nothing on the screen.
export function offsetLimits(g: Geometry, col = g.col, row = g.row) {
  const { f, W, H, A, r } = g;
  const bx = anchorX(g, col), by = anchorY(g, row);
  // Where the box's left and top edges may go, and how far each is from the point it is held by.
  const [l0, l1] = edgeRange(g, r.width, f.left, W), [t0, t1] = edgeRange(g, r.height, f.top, H);
  const held = holdAt(g, col, row), left = held.x - r.left, above = held.y - r.top, n = offsetLimit(g);
  const span = (lo: number, hi: number): [number, number] => {
    if (hi - lo < 1e-9) {
      const mid = clamp(roundTo(lo, g.step), -n, n);  // as long as the display: centred
      return [mid, mid];
    }
    const a = clamp(ceilTo(lo, g.step), -n, n), b = clamp(floorTo(hi, g.step), -n, n);
    return [a, Math.max(a, b)];
  };
  const [x0, x1] = span(((l0 + left - bx) / A) * 100, ((l1 + left - bx) / A) * 100);
  const [y0, y1] = span(((t0 + above - by) / H) * 100, ((t1 + above - by) / H) * 100);
  return { x0, x1, y0, y1 };
}

// The offsets the panel is shown at: the stored ones, unless keeping a quarter of it on its display
// stops it short of them (an older setting, or a theme made on a display of another shape). The
// picture's pixels are whole, so within a pixel and a half the stored values are taken as exact.
export function shownOffset(g: Geometry) {
  const vx = ((g.rx - g.bx) / g.A) * 100, vy = ((g.ry - g.by) / g.H) * 100;
  return {
    ox: Math.abs(g.rx - g.bx - (g.ox / 100) * g.A) <= 1.5 ? g.ox : roundTo(vx, g.step),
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
// nine anchors, or the one it is pinned to, and an offset from it. It may go past the display's edges until only a quarter of
// it is left on (edgeRange). Unless `free`, it snaps when the point it would be held by comes
// near an anchor's line (the offset is then exactly zero, which puts that point on the anchor, not
// the middle of its box), when an edge comes near the display's edge -- so an edge stops flush
// with it first, and dragging on carries it past -- or when an edge or its middle comes near
// another panel's.
export function placeDragged(g: Geometry, dx: number, dy: number, opt: { free?: boolean; others?: Rect[] } = {}) {
  const { f, W, H, A, r } = g;
  const [l0, l1] = edgeRange(g, r.width, f.left, W), [t0, t1] = edgeRange(g, r.height, f.top, H);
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
  // One laid on a plane stays held by the point that is told about, and a pinned one by the one it is pinned by.
  const stays = g.laid || g.pin;
  const col = stays ? g.col : fx < W / 3 ? 0 : fx < (W * 2) / 3 ? 1 : 2, row = stays ? g.row : fy < H / 3 ? 0 : fy < (H * 2) / 3 ? 1 : 2;
  const bx = anchorX(g, col), by = anchorY(g, row);
  // Held at another anchor, a turned panel turns about another point of its box; that point is
  // where it is drawn now, so held there it is drawn where it is.
  const held = holdAt(g, col, row), rx = held.x + dx, ry = held.y + dy;
  // On the same anchor, the offset moves by exactly what the pointer did.
  const shown = shownOffset(g);
  let ox = col === g.col ? shown.ox + (dx / A) * 100 : ((rx - bx) / A) * 100;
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
// of it still on the display (below 0 or above 100 when the panel hangs past an edge). The
// middle is the point the panel is held by when it is centred (the
// middle of its lines without a marker that hangs beside them, such as AM/PM), so a clock
// snapped to the display's middle reads 50. It is reckoned from the stored offsets, not the
// picture's whole pixels, so a value typed in reads back as typed.
function middle(g: Geometry) {
  const s = shownOffset(g), m = holdAt(g, 1, 1);
  return { x: g.bx + (s.ox / 100) * g.A + (m.x - g.rx), y: g.by + (s.oy / 100) * g.H + (m.y - g.ry) };
}
export function centreOf(g: Geometry) {
  const { f, W, H, r } = g, m = middle(g), held = holdAt(g, 1, 1);
  // From where the box's near edge may go (edgeRange) and how far the middle is from that edge.
  const span = ([e0, e1]: [number, number], before: number, start: number, size: number): [number, number] => {
    if (e1 - e0 < 1e-9) return [50, 50];  // as long as the display: centred
    const lo = ((e0 + before - start) / size) * 100, hi = ((e1 + before - start) / size) * 100;
    return [ceilTo(lo, g.step), floorTo(hi, g.step)];
  };
  const [x0, x1] = span(edgeRange(g, r.width, f.left, W), held.x - r.left, f.left, W);
  const [y0, y1] = span(edgeRange(g, r.height, f.top, H), held.y - r.top, f.top, H);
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

// What pins a panel to one of the nine anchors, or with none lets its anchor follow its position again,
// where it is now: the anchor it is then held by, and its offsets from that.
export function pinnedTo(g: Geometry, anchor: string | null) {
  const pin = anchor !== null, { f, W, H, r } = g;
  const h: Geometry = { ...g, pin, A: acrossOf(pin, W, H), M: marginOf(g.margin, pin, W, H) };
  const third = (v: number, length: number) => (v < length / 3 ? 0 : v < (length * 2) / 3 ? 1 : 2);
  const i = pin ? Math.max(0, ANCHORS.indexOf(anchor)) : g.laid ? g.row * 3 + g.col
    : third(r.top + r.height / 2 - f.top, H) * 3 + third(r.left + r.width / 2 - f.left, W);
  const col = i % 3, row = Math.floor(i / 3), held = holdAt(g, col, row), s = shownOffset(g), lim = offsetLimits(h, col, row);
  // From the stored offsets rather than the picture's whole pixels, as middle() reckons.
  const x = g.bx + (s.ox / 100) * g.A + held.x - g.rx, y = g.by + (s.oy / 100) * H + held.y - g.ry;
  return {
    anchor: ANCHORS[i],
    ox: clamp(roundTo(((x - anchorX(h, col)) / h.A) * 100, KEEP_STEP), lim.x0, lim.x1),
    oy: clamp(roundTo(((y - anchorY(h, row)) / H) * 100, KEEP_STEP), lim.y0, lim.y1),
  };
}
// How far a pinned panel's margin alone puts it from the display's corner, side or middle it is pinned to, in percent
// of the display's height: with its offsets, how far the panel is from there, which is how its position is said.
export const pinnedMargin = (g: Geometry) => ({ x: (1 - g.col) * g.margin, y: (1 - g.row) * g.margin });

// A point turned `deg` degrees clockwise about (cx, cy), on the stage, whose y runs down.
export function turnPoint(x: number, y: number, cx: number, cy: number, deg: number) {
  if (!deg) return { x, y };
  const a = (deg * Math.PI) / 180, c = Math.cos(a), s = Math.sin(a);
  return { x: cx + (x - cx) * c - (y - cy) * s, y: cy + (x - cx) * s + (y - cy) * c };
}
// Where a corner of a panel's box ('nw', 'ne', 'sw', 'se') is on the stage, turned and tilted as the panel is.
export function cornerOf(g: Geometry, name: string) {
  const { fr } = g;
  return placed(g, name.includes('w') ? fr.left : fr.left + fr.width, name.includes('n') ? fr.top : fr.top + fr.height);
}
// A box's four corners, clockwise from its top left, turned and tilted as it is; or those of another box, `of`,
// that goes with it.
export const quadOf = (r: Rect, turn: number, tilt: Tilt | null, of = r) =>
  [[of.left, of.top], [of.left + of.width, of.top], [of.left + of.width, of.top + of.height], [of.left, of.top + of.height]].map(([x, y]) => pointOn(r, turn, tilt, x, y));
// A panel resized from a corner of its box grows away from the opposite corner, which stays where
// it is -- turned with the panel, where it is turned. The native side scales a panel about the point
// it is held by, so the offsets move that point to where scaling about the corner takes it.
export function fixedCorner(g: Geometry, handle: string) {
  return cornerOf(g, (handle.includes('n') ? 's' : 'n') + (handle.includes('w') ? 'e' : 'w'));
}
// The smallest and largest scales about a point `o` that keep all the panel covers on its display as
// edgeRange says, and it no larger than the native side draws it at its size (keepon.ts largestAlong).
// The point itself may be past an edge: shrinking towards it could then take the box off the display.
export function scaleRange(g: Geometry, o: { x: number; y: number }): [number, number] {
  const { f, W, H, r } = g;
  const kind = kindOf(g);
  return scaleLimits([
    { lo: r.left, n: r.width, at: o.x, start: f.left, length: W, most: largestAlong(kind, true, W, H) },
    { lo: r.top, n: r.height, at: o.y, start: f.top, length: H, most: largestAlong(kind, false, W, H) },
  ], kind, g.px);
}
export function offsetsScaledAbout(g: Geometry, o: { x: number; y: number }, scale: number) {
  const shown = shownOffset(g);
  const hx = o.x + (g.rx - o.x) * scale, hy = o.y + (g.ry - o.y) * scale;
  const n = offsetLimit(g);
  return { ox: clamp(roundTo(shown.ox + ((hx - g.rx) / g.A) * 100, KEEP_STEP), -n, n), oy: clamp(roundTo(shown.oy + ((hy - g.ry) / g.H) * 100, KEEP_STEP), -n, n) };
}
// The offsets that keep a panel's middle where it is as it is turned to `turn` degrees. It turns
// about the point its anchor holds, so that point goes round the middle by the change of turn and
// the offsets follow it; a panel held by its middle keeps its offsets.
// On a plane its corners lay it on, which that point then is elsewhere on, the plane follows as well.
export const offsetsTurnedTo = (g: Geometry, turn: number): { ox: number; oy: number; plane?: string } =>
  (g.laid ? laidAt(g, heldIn(g, turn)) : offsetsHeldAt(g, placed(g, g.hx[g.col], g.hy[g.row], turn)));
// The offsets that put the point a panel is held by at `p`.
export function offsetsHeldAt(g: Geometry, p: { x: number; y: number }) {
  const shown = shownOffset(g), n = offsetLimit(g);
  if (Math.hypot(p.x - g.rx, p.y - g.ry) < 1e-3) return shown;
  return { ox: clamp(roundTo(shown.ox + ((p.x - g.rx) / g.A) * 100, KEEP_STEP), -n, n), oy: clamp(roundTo(shown.oy + ((p.y - g.ry) / g.H) * 100, KEEP_STEP), -n, n) };
}
// The point a panel is held by, of its box drawn flat once it is turned `turn` degrees.
const heldIn = (g: Geometry, turn = g.turn): Point => {
  const m = middleOf(g.fr);
  return turnPoint(g.hx[g.col], g.hy[g.row], m.x, m.y, turn);
};
// What sets a panel that lies on the plane it is seen on now, held by the point `held` of its box drawn flat.
export function laidAt(g: Geometry, held = heldIn(g)) {
  const m = middleOf(g.fr), tilt = g.tilt ?? FLAT;
  return { plane: planeText(about(tilt, { x: held.x - m.x, y: held.y - m.y }), g.em), ...offsetsHeldAt(g, seenAbout(tilt, m, held)) };
}
// The plane of a panel laid on one, told about the point it would be held by at another anchor.
export const planeHeldAt = (g: Geometry, anchor: string) => {
  const i = Math.max(0, ANCHORS.indexOf(anchor));
  return laidAt(g, heldIn({ ...g, col: i % 3, row: Math.floor(i / 3) })).plane;
};
// Where the corners that lay a panel on a plane are on the stage, clockwise from its top left.
export const planeCorners = (g: Geometry, tilt = g.tilt) => quadOf(g.fr, g.turn, tilt, g.around);
// A panel laid with its corners, clockwise from its top left, at `to` on the stage: what sets that, its box drawn
// flat put where its middle is then seen, and how it is seen. Null where it cannot lie so (tilt.ts laidOn).
export function cornersTo(g: Geometry, to: Point[]) {
  const held = heldIn(g), m = middleOf(g.fr), on = laidOn(planeCorners(g, null), to, held);
  if (!on) return null;
  const o = { x: m.x - held.x, y: m.y - held.y }, at = seenAbout(on.plane, { x: 0, y: 0 }, o);
  const dx = on.at.x + at.x - m.x, dy = on.at.y + at.y - m.y;
  return {
    plane: planeText(on.plane, g.em), ...offsetsHeldAt(g, on.at), tilt: about(on.plane, o),
    box: { ...g.fr, left: g.fr.left + dx, top: g.fr.top + dy },
  };
}
// The corners a panel's reflection is seen with: its edge's start and end, then its far ones at the end and the start.
export const mirrorQuad = (m: Mirror, fr: Rect, tilt: Tilt | null) => mirrored(m).map(p => seenAbout(tilt, middleOf(fr), p));
// Its reflection with the far corner at the edge's start (0) or end (1) at `p` on the stage.
export function farCornerTo(g: Geometry, which: number, p: Point) {
  const lie = g.mirror && lieTo(g.mirror, which, flatAbout(g.tilt, middleOf(g.fr), p));
  return lie && { lie, text: lieText(lie, g.em) };
}
// The same as a panel is tilted: seen at `x` and `y` degrees and `perspective` (p1.rotate-x and the rest), its
// middle stays where it is.
export function offsetsTiltedTo(g: Geometry, size: number, x: number, y: number, perspective: number) {
  const tilt = tiltOf(x, y, perspective, (size / 100) * g.H, g.fr.width, g.fr.height, g.turn);
  return offsetsHeldAt(g, placed(g, g.hx[g.col], g.hy[g.row], g.turn, tilt));
}
// How a panel is tilted at angles (p1.rotate-x, p1.rotate-y, p1.perspective).
export interface Angles { x: number; y: number; perspective: number }
export const anglesOf = (instId: string, pk: string): Angles =>
  ({ x: +valueOf(instId, pk + '.rotate-x') || 0, y: +valueOf(instId, pk + '.rotate-y') || 0, perspective: +valueOf(instId, pk + '.perspective') || 0 });
// How a panel's box is seen once it is `w` by `h`; `size` is the panel's own (p1.size).
const tiltedAs = (g: Geometry, size: number, { x, y, perspective }: Angles) => (w: number, h: number) =>
  g.tilt && tiltOf(x, y, perspective, (size / 100) * g.H, w, h, g.turn);
// How much wider (`across`) or taller a panel's box is once a side of it has gone as far as the pointer, `by` on
// the stage, the side across from it staying where it is; from `least` to `most` long.
export function sideGrown(g: Geometry, across: boolean, near: boolean, by: { x: number; y: number }, size: number, angles: Angles, least: number, most: number) {
  const { width, height } = g.fr, way = seenAlong(g.tilt, across, width, height, g.turn);
  const along = (by.x * way.x + by.y * way.y) * (near ? 1 : -1);
  if (!g.tilt) return along;
  if (g.laid) {
    // On the plane it lies on, the side follows the pointer there.
    const a = ((g.turn + (across ? 0 : 90)) * Math.PI) / 180, half = ((near ? 1 : -1) * (across ? width : height)) / 2, m = middleOf(g.fr);
    const side = { x: m.x + Math.cos(a) * half, y: m.y + Math.sin(a) * half }, s = seenAbout(g.tilt, m, side);
    const to = flatAbout(g.tilt, m, { x: s.x + by.x, y: s.y + by.y });
    return clamp(((to.x - side.x) * Math.cos(a) + (to.y - side.y) * Math.sin(a)) * (near ? 1 : -1), least - (across ? width : height), most - (across ? width : height));
  }
  return longAs(way.length + along, least, most, across, width, height, g.turn, tiltedAs(g, size, angles)) - (across ? width : height);
}
// A side of a panel's box moved, its width (`across`) or height larger by `grown`, `near` when its left or top
// side stays where it is seen: the box it makes, how that is seen, and the offsets. The side moves along the
// way the box runs once turned; the native side grows the box from the point it is held by, which its offsets
// therefore follow.
export function sideMoved(g: Geometry, across: boolean, near: boolean, grown: number, size: number, angles: Angles): { box: Rect; tilt: Tilt | null; ox: number; oy: number; plane?: string } {
  const { fr, turn } = g, m = middleOf(fr), was = across ? fr.width : fr.height;
  const w = Math.max(1, fr.width + (across ? grown : 0)), h = Math.max(1, fr.height + (across ? 0 : grown));
  const a = (turn * Math.PI) / 180, ax = across ? Math.cos(a) : -Math.sin(a), ay = across ? Math.sin(a) : Math.cos(a);
  if (g.laid && g.tilt) {
    // It goes on lying on the same plane: its middle goes half as far along it, and the point it is held by its share.
    const by = (near ? 1 : -1) * grown, held = heldIn(g), share = (across ? g.col / 2 : g.row / 2) - (near ? 0 : 1);
    const o = { x: (ax * by) / 2, y: (ay * by) / 2 }, at = seenAbout(g.tilt, m, { x: m.x + o.x, y: m.y + o.y });
    return { box: { left: at.x - w / 2, top: at.y - h / 2, width: w, height: h }, tilt: about(g.tilt, o), ...laidAt(g, { x: held.x + ax * share * grown, y: held.y + ay * share * grown }) };
  }
  const tilt = tiltedAs(g, size, angles)(w, h);
  const away = near ? -1 : 1, half = (away * was) / 2, after = half + (away * grown) / 2;
  // The middle of the side that stays, from the middle of the box, seen before and after.
  const from = seenAbout(g.tilt, m, { x: m.x + half * ax, y: m.y + half * ay }), to = seenAbout(tilt, m, { x: m.x + after * ax, y: m.y + after * ay });
  const dx = from.x - to.x, dy = from.y - to.y;
  // The point it is held by sits at the same share of the box, along the way it grows.
  const own = (across ? g.col / 2 - 0.5 : g.row / 2 - 0.5) * grown;
  const held = turnPoint(g.hx[g.col], g.hy[g.row], m.x, m.y, turn), p = seenAbout(tilt, m, { x: held.x + own * ax, y: held.y + own * ay });
  return { box: { left: m.x + dx - w / 2, top: m.y + dy - h / 2, width: w, height: h }, tilt, ...offsetsHeldAt(g, { x: p.x + dx, y: p.y + dy }) };
}
// Where a point of the stage is on a panel's box as it is drawn flat: how a pointer goes round a tilted panel.
export const flatOn = (g: Geometry, p: { x: number; y: number }) => flatAbout(g.tilt, middleOf(g.fr), p);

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
    // And of a tilted one, the point of the box drawn flat that is seen there.
    const box = boxOf(b), mx = (box.left + box.right) / 2, my = (box.top + box.bottom) / 2;
    const on = flatAbout(tiltIn(b, 1), { x: mx, y: my }, { x: px, y: py }), q = b.rotate ? turnPoint(on.x, on.y, mx, my, -b.rotate) : on;
    if (q.x < box.left - pad || q.x > box.right + pad || q.y < box.top - pad || q.y > box.bottom + pad) continue;
    const s = b.instance !== 'wallpaper' && pv.screens.length > 1 ? pv.screens[b.screen] : undefined;
    if (s && (px < s.left || px > s.right || py < s.top || py > s.bottom)) continue;
    found.push({ b, area: (box.right - box.left) * (box.bottom - box.top), level: b.instance === 'wallpaper' ? -1 : stackIndex(b.instance) });
  }
  // Stable: of two alike, the earlier stays first, as hitTest picked before.
  return found.sort((a, c) => c.level - a.level || a.area - c.area).map(f => f.b);
}
