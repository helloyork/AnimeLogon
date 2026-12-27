// A panel pinned to one of the nine anchors of its display (editor/geometry.ts pinnedTo): it stays where it is as it
// is pinned and let go of, and its offsets then go by the display's height, so that a row of them keeps its gaps.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser.
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} };
Object.assign(globalThis, {
  window: globalThis,
  addEventListener() {},
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '?window=editor', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  chrome: { webview: { postMessage: () => {}, addEventListener() {} } },
});
const { ANCHORS, pinnedMargin, pinnedTo, placeCentre, placeDragged, offsetLimits } = await import('../src/editor/geometry.ts');

const near = (a, b, within = 0.02) => assert.ok(Math.abs(a - b) <= within, `${a} is not ${b}`);
// A panel `width` by `height` held by `anchor` at these offsets on a display W by H, as geometry() has it.
function panel(W, H, { anchor = 'bottom-left', ox = 0, oy = 0, margin = 7, pin = false, width = 200, height = 60 } = {}) {
  const i = ANCHORS.indexOf(anchor), col = i % 3, row = Math.floor(i / 3), A = pin ? H : W, M = (margin / 100) * (pin ? H : Math.min(W, H));
  const bx = [M, W / 2, W - M][col], by = [M, H / 2, H - M][row], rx = bx + (ox / 100) * A, ry = by + (oy / 100) * H;
  const left = rx - (col / 2) * width, top = ry - (row / 2) * height, r = { left, top, width, height };
  return {
    f: { left: 0, top: 0, width: W, height: H }, W, H, M, margin, pin, A, col, row, r, fr: r, around: r, turn: 0, tilt: null, laid: false, em: 50, mirror: null,
    ox, oy, bx, by, rx, ry, hx: [left, left + width / 2, left + width], hy: [top, top + height / 2, top + height], step: 0.1, part: false, big: true, limit: 500, px: 1,
  };
}
// The left of a panel so held on a display W by H.
const leftOf = (at, W, H) => panel(W, H, { ...at, pin: true }).r.left;

test('a panel stays where it is as it is pinned, and as it is let go of', () => {
  for (const [W, H] of [[1920, 1080], [2560, 1080], [1080, 1920]])
    for (const anchor of ANCHORS) {
      const g = panel(W, H, { ox: 12, oy: -9 }), p = pinnedTo(g, anchor), on = panel(W, H, { ...p, pin: true });
      assert.equal(p.anchor, anchor);
      near(on.r.left, g.r.left, 0.2);
      near(on.r.top, g.r.top, 0.2);
      const free = pinnedTo(on, null), off = panel(W, H, free);
      near(off.r.left, g.r.left, 0.4);
      near(off.r.top, g.r.top, 0.4);
    }
  // Let go of, it is held by the anchor nearest it, as a drag holds it.
  assert.equal(pinnedTo(panel(1920, 1080, { anchor: 'top-right', pin: true }), null).anchor, 'top-right');
  assert.equal(pinnedTo(panel(1920, 1080, { anchor: 'top-right', ox: -90, pin: true }), null).anchor, 'top');
});

test('a row pinned to a corner keeps its gaps on a display of any shape', () => {
  const row = [0, 15, 30].map(ox => pinnedTo(panel(1920, 1080, { ox }), 'bottom-left'));
  const gaps = (W, H) => [1, 2].map(i => leftOf(row[i], W, H) - leftOf(row[i - 1], W, H));
  for (const [W, H] of [[2560, 1080], [1440, 1080], [3840, 1080]]) gaps(W, H).forEach((gap, i) => near(gap, gaps(1920, 1080)[i], 0.01));
});

test('dragged, a pinned panel keeps its anchor and one that is not follows its position', () => {
  const pinned = placeDragged(panel(1920, 1080, { pin: true }), 1200, -700, { free: true });
  assert.equal(pinned.anchor, 'bottom-left');
  near(pinned.ox, (1200 / 1080) * 100, 0.1);
  near(pinned.oy, (-700 / 1080) * 100, 0.1);
  const free = placeDragged(panel(1920, 1080), 1200, -700, { free: true });
  assert.equal(free.anchor, 'top-right');
  // Its middle set, as Home and the fields do, it goes there.
  const mid = placeCentre(panel(1920, 1080, { pin: true }), 50, 50), at = panel(1920, 1080, { ...mid, pin: true }).r;
  near(at.left + at.width / 2, 960, 1);
  near(at.top + at.height / 2, 540, 1);
});

test('a pinned panel is said to be as far from its corner as its margin and offsets put it', () => {
  assert.deepEqual(pinnedMargin(panel(1920, 1080, { pin: true })), { x: 7, y: -7 });
  assert.deepEqual(pinnedMargin(panel(1920, 1080, { anchor: 'top-right', pin: true })), { x: -7, y: 7 });
  assert.equal(pinnedMargin(panel(1920, 1080, { anchor: 'center', pin: true })).x, 0);
  // It may go as far as leaves a quarter of it on the display, however wide that is.
  const lim = offsetLimits(panel(2560, 1080, { pin: true }));
  near(lim.x1, ((2560 - 50 - 75.6) / 1080) * 100, 0.1);
});
