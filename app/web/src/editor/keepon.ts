// How far past its display's edges a box may be placed, and how large it may be: the rules the native
// side draws it by (render/include/animelogon/skinview.h: kPanelStaysOn, kPanelLargest, PanelShift;
// common/src/plugin.cpp Kept), so that the stage shows where and how large the logon screen will draw
// it. Pure, so it can be tested.

// A panel may hang past the edges of its display, cut off there as the logon screen cuts it, but at least
// this much of it stays on the display in each direction, so it is never lost and can always be grabbed
// back: a quarter of its box, or for a format 2 panel longer than the display a quarter of the display.
export const STAYS_ON = 0.25;
// A format 2 panel may be as large as this many times its display in each direction, and no larger: a ring
// of a spectrum far larger than the screen, a clock whose digits run off it. Across a display taller than
// wide it keeps within its margins as it always did (skinview.h kPanelLargest).
export const LARGEST = 4;
// How far a format 2 panel's offsets go, in percent of its display: far enough to place a panel as large
// as LARGEST allows anywhere the rule above lets it go, from any anchor.
export const OFFSET_LIMIT = 500;

// What is placed: a format 2 panel ('large'), a format 1 panel ('panel'), or a plugin's part ('part').
export type Kind = 'large' | 'panel' | 'part';

// Where the near edge (left or top) of a box `size` long may lie on a display that starts at `start`
// and is `length` long, as the native side keeps it:
// - a format 2 panel keeps STAYS_ON of the shorter of it and the display on the display; one as long as
//   the display -- from its length to `px` more, a pixel of the picture: a band or a spectrum across the
//   whole display -- is centred on it;
// - a format 1 panel keeps STAYS_ON of its box on the display, and one at least as long as the display
//   is centred on it;
// - a plugin's part keeps a quarter of its own box on, however large, and is never centred.
export function edgeRange(size: number, start: number, length: number, kind: Kind = 'large', px = 1): [number, number] {
  const centred = kind === 'panel' ? size >= length : kind === 'large' && size >= length && size <= length + px;
  if (centred) {
    const mid = start + (length - size) / 2;
    return [mid, mid];
  }
  const keep = STAYS_ON * (kind === 'large' ? Math.min(size, length) : size);
  return [start + keep - size, start + length - keep];
}

// How many times its display a box may be along a direction (`across` it or down it) before the native
// side draws it smaller or centres it: a format 2 panel LARGEST, but across a display taller than wide no
// more than the display; a format 1 panel no longer than the display (longer, it is centred); a part any size.
export function largestAlong(kind: Kind, across: boolean, width: number, height: number) {
  if (kind === 'part') return Infinity;
  if (kind === 'panel') return 1;
  return across && width < height ? 1 : LARGEST;
}

// A spectrum is no wider than its display while it is flat, however wide it is set, and once tilted as wide as
// that (common/components/spectrum.alc). The width to set as it is tilted for it not to leap there but stay as
// wide as it is drawn, `drawn` pixels of `em` pixels each, its bands `height` em high; null where that is as wide
// as it is set.
export function widthKept(set: number, height: number, drawn: number, em: number): string | null {
  const is = Math.ceil((drawn / em / height) * 10 - 1e-6) / 10;
  return Number.isFinite(is) && is < set - 1e-6 ? String(Math.max(1, is)) : null;
}

// A box along one direction, scaled by s about a point: its near edge at `lo`, `n` long at s = 1, scaled
// about `at`; its display from `start`, `length` long; and how many times the display it may be (`most`).
export interface Along {
  lo: number;
  n: number;
  at: number;
  start: number;
  length: number;
  most: number;
}

// Whether a box scaled by `s` keeps to the rules along each direction: no larger than it may be, and on
// its display as edgeRange says (within half of `px`, a pixel of the picture).
export function scaledFits(axes: Along[], s: number, kind: Kind = 'large', px = 1): boolean {
  const e = px / 2;
  return axes.every(({ lo, n, at, start, length, most }) => {
    if (!n) return true;
    const size = n * s, near = at + (lo - at) * s;
    if (size > most * length + e) return false;
    const [a, b] = edgeRange(size, start, length, kind, px);
    if (a === b) return kind !== 'panel';  // as long as the display, where it is centred; a format 1 one stays shorter
    return near >= a - e && near <= b + e;
  });
}

// The smallest and largest scales about a point that keep a box to the rules (scaledFits), found from
// where it is (scale 1) outwards: shrinking towards a point past the display's edge may take the box off
// it, growing it is bounded by how large it may be. A box out of the rules already keeps its size.
export function scaleLimits(axes: Along[], kind: Kind = 'large', px = 1): [number, number] {
  const fits = (s: number) => scaledFits(axes, s, kind, px);
  if (!fits(1)) return [1, 1];
  const edge = (good: number, bad: number) => {
    for (let i = 0; i < 48; i++) {
      const mid = (good + bad) / 2;
      if (fits(mid)) good = mid;
      else bad = mid;
    }
    return good;
  };
  let hi = 1;
  while (hi < 1e4 && fits(hi * 2)) hi *= 2;
  const most = hi >= 1e4 ? Infinity : edge(hi, hi * 2);
  let lo = 1;
  while (lo > 1e-4 && fits(lo / 2)) lo /= 2;
  const least = lo <= 1e-4 ? 0 : edge(lo, lo / 2);
  return [least, most];
}
