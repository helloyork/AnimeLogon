// Zooming the stage about a point and moving it (src/editor/stageview.ts), and how far past its display a
// panel may be placed and how large it may be (src/editor/keepon.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { FIT, KEEP_IN, keptView, pannedBy, shownStage, stageAt, zoomedAbout, zoomStep, ZOOM_MAX, ZOOM_MIN } from '../src/editor/stageview.ts';
import { edgeRange, largestAlong, LARGEST, scaledFits, scaleLimits, widthKept } from '../src/editor/keepon.ts';

// A well 1000 by 700 with room for a 16:9 stage 896 by 504, its middle at (500, 342).
const room = { width: 896, height: 504, cx: 500, cy: 342, wellW: 1000, wellH: 700 };
const near = (a, b, within = 1e-6) => Math.abs(a - b) <= within;
// Where on the stage, as fractions of it, the well's point (x, y) is.
const under = (v, x, y) => {
  const s = stageAt(room, v);
  return [(x - s.left) / s.width, (y - s.top) / s.height];
};

test('a zoom keeps the point of the stage under the pointer under it, at every zoom and wherever the point is', () => {
  const points = [[500, 342], [180, 150], [940, 600], [53, 91], [948, 593], [120, 560]];
  for (const [x, y] of points) {
    let v = FIT;
    const [u0, w0] = under(v, x, y);
    // In by wheel steps to the most, out to the least, and in again; then a pinch's small steps.
    const factors = [...Array(14).fill(1.25), ...Array(30).fill(0.8), ...Array(9).fill(1.25), ...Array(40).fill(1.013)];
    for (const f of factors) {
      v = zoomedAbout(room, v, x, y, f);
      const [u, w] = under(v, x, y);
      assert.ok(near(u, u0, 1e-9) && near(w, w0, 1e-9), `at (${x}, ${y}), zoom ${v.zoom}: ${u}, ${w} for ${u0}, ${w0}`);
      assert.ok(v.zoom >= ZOOM_MIN - 1e-12 && v.zoom <= ZOOM_MAX + 1e-12);
    }
  }
});

test('as drawn on whole device pixels, the point seen under the pointer when a zoom begins stays within half a device pixel of it', () => {
  for (const dpr of [1, 1.25, 1.5]) {
    for (const [x, y] of [[500, 342], [181, 150], [939, 601], [57, 95]]) {
      // From a view whose stage is drawn off its exact place.
      let v = { zoom: 1.137, fx: 0.4713, fy: 0.5291 }, zooming = null;
      const seen = s => [(x - s.left) / s.width, (y - s.top) / s.height];
      const [u0, w0] = seen(shownStage(room, v, dpr));
      for (const f of [...Array(12).fill(1.25), ...Array(25).fill(0.8), ...Array(30).fill(1.02)]) {
        ({ view: v, zooming } = zoomStep(room, v, x, y, f, dpr, zooming));
        const s = shownStage(room, v, dpr), [u, w] = seen(s);
        assert.ok(Math.abs((u - u0) * s.width) <= 0.5 / dpr + 1e-6 && Math.abs((w - w0) * s.height) <= 0.5 / dpr + 1e-6,
          `dpr ${dpr} at (${x}, ${y}) zoom ${v.zoom}: ${(u - u0) * s.width}, ${(w - w0) * s.height}`);
      }
      // A step from another place, or after the view was changed otherwise, begins a zoom of its own.
      const moved = zoomStep(room, pannedBy(room, v, 3, 0), x, y, 1.25, dpr, zooming);
      assert.notEqual(moved.zooming.u, zooming.u);
    }
  }
});

test('the zoom stops at its limits, and a step past them does not move the stage', () => {
  let v = FIT;
  for (let i = 0; i < 40; i++) v = zoomedAbout(room, v, 300, 200, 1.5);
  assert.equal(v.zoom, ZOOM_MAX);
  const at = stageAt(room, v), again = stageAt(room, zoomedAbout(room, v, 300, 200, 1.5));
  assert.ok(near(at.left, again.left) && near(at.top, again.top));
  for (let i = 0; i < 80; i++) v = zoomedAbout(room, v, 300, 200, 0.7);
  assert.equal(v.zoom, ZOOM_MIN);
});

test('the stage drawn is on whole device pixels, within half of one of where it is, at 100, 125 and 150 %', () => {
  for (const dpr of [1, 1.25, 1.5]) {
    let v = FIT;
    for (let i = 0; i < 9; i++) {
      v = zoomedAbout(room, v, 233.3, 417.7, 1.17);
      const exact = stageAt(room, v), shown = shownStage(room, v, dpr);
      for (const edge of [shown.left, shown.top, shown.left + shown.width, shown.top + shown.height]) assert.ok(near(edge * dpr, Math.round(edge * dpr), 1e-9));
      assert.ok(Math.abs(shown.left - exact.left) <= 0.5 / dpr + 1e-9 && Math.abs(shown.top - exact.top) <= 0.5 / dpr + 1e-9);
      assert.ok(Math.abs(shown.left + shown.width - exact.left - exact.width) <= 0.5 / dpr + 1e-9);
    }
  }
});

test('a zoom about a point beside the stage keeps the stage within reach', () => {
  // Zoomed out, then in about a point far beside the stage: it would leave the well.
  let v = { zoom: 0.3, fx: 0.5, fy: 0.5 };
  for (let i = 0; i < 12; i++) v = zoomedAbout(room, v, 990, 690, 1.25);
  const s = stageAt(room, v);
  assert.ok(s.left <= room.wellW - KEEP_IN + 1e-9 && s.left + s.width >= KEEP_IN - 1e-9);
  assert.ok(s.top <= room.wellH - KEEP_IN + 1e-9 && s.top + s.height >= KEEP_IN - 1e-9);
});

test('a move keeps some of the stage in the well, and never jumps from where a zoom left it', () => {
  let v = pannedBy(room, FIT, -5000, 0);
  let s = stageAt(room, v);
  assert.ok(near(s.left + s.width, KEEP_IN));
  v = pannedBy(room, v, 0, 5000);
  s = stageAt(room, v);
  assert.ok(near(s.top, room.wellH - KEEP_IN));
  // Moved until its right part is at the well's left edge, then zoomed out about a point there on it:
  // past the rule, but where the zoom put it. Moving it on outwards does nothing, back in moves it.
  let z = pannedBy(room, FIT, -880, 0);
  z = zoomedAbout(room, z, 10, 342, 0.5);
  const before = stageAt(room, z);
  assert.ok(before.left + before.width < KEEP_IN);
  assert.ok(near(stageAt(room, pannedBy(room, z, -50, 0)).left, before.left, 1e-9));
  assert.ok(near(stageAt(room, pannedBy(room, z, 30, 0)).left, before.left + 30, 1e-9));
  // A new size of the well keeps the zoom and the point at its middle.
  const kept = keptView({ ...room, width: 700, height: 394, wellW: 800 }, { zoom: 2, fx: 0.3, fy: 0.6 });
  assert.deepEqual(kept, { zoom: 2, fx: 0.3, fy: 0.6 });
});

test('a format 2 panel keeps a quarter of the display on it once longer, and one as long as the display is centred', () => {
  // Shorter than the display: from three quarters of it before the start to a quarter before the end.
  assert.deepEqual(edgeRange(100, 0, 1000), [-75, 975]);
  // Longer: a quarter of the display covered.
  assert.deepEqual(edgeRange(3000, 0, 1000), [-2750, 750]);
  assert.deepEqual(edgeRange(3000, 200, 1000), [-2550, 950]);
  // As long as the display, up to a pixel of the picture longer: centred.
  assert.deepEqual(edgeRange(1000, 0, 1000), [0, 0]);
  assert.ok(edgeRange(1000.8, 0, 1000).every(e => near(e, -0.4, 1e-9)));
  assert.deepEqual(edgeRange(1002, 0, 1000, 'large', 2), [-1, -1]);
  assert.notDeepEqual(edgeRange(1001.5, 0, 1000), [-0.75, -0.75]);
  // A format 1 panel as it always was: centred once as long as the display.
  assert.deepEqual(edgeRange(3000, 0, 1000, 'panel'), [-1000, -1000]);
  assert.deepEqual(edgeRange(100, 0, 1000, 'panel'), [-75, 975]);
  // A plugin's part: a quarter of its own box, never centred.
  assert.deepEqual(edgeRange(3000, 0, 1000, 'part'), [-2250, 250]);
});

test('how large a panel may be', () => {
  assert.equal(largestAlong('large', true, 1920, 1080), LARGEST);
  assert.equal(largestAlong('large', false, 1080, 1920), LARGEST);
  assert.equal(largestAlong('large', true, 1080, 1920), 1);
  assert.equal(largestAlong('panel', false, 1920, 1080), 1);
  assert.equal(largestAlong('part', true, 1920, 1080), Infinity);
});

test('a corner dragged scales a format 2 panel up to four displays, and down until a quarter would leave', () => {
  // A box 200 by 100 in the middle of a 1000 by 500 display, scaled about its top-left corner.
  const axes = (lo, n, at, length) => ({ lo, n, at, start: 0, length, most: LARGEST });
  const box = [axes(400, 200, 400, 1000), axes(200, 100, 200, 500)];
  const [least, most] = scaleLimits(box);
  assert.equal(least, 0);  // its corner stays on the display however small
  // Growing right and down from (400, 200): four displays wide is 4000, 20 times; down, 2000 is 20 times too.
  assert.ok(near(most, 20, 0.01), String(most));
  // Grown well past the display it still fits; past four displays it does not.
  assert.ok(scaledFits(box, 15) && !scaledFits(box, 20.1));
  // About a corner past the display's left edge: shrinking towards it takes the box off the display.
  const off = [axes(-150, 200, -150, 1000), axes(200, 100, 200, 500)];
  const [l2] = scaleLimits(off);
  // Its right edge must stay a quarter of the box in: -150 + 200 s >= 50 s, so s >= 1.
  assert.ok(near(l2, 1, 0.01), String(l2));
  // A format 1 panel stops at the display's size, as it did.
  const [, m1] = scaleLimits(box.map(a => ({ ...a, most: 1 })), 'panel');
  assert.ok(near(m1, 5, 1e-6), String(m1));
});

test('a spectrum cut to its display is set as wide as it is drawn when it is tilted', () => {
  // 20.2 percent of 1440 pixels an em: the display is 8.8 em wide.
  const em = 0.202 * 1440;
  assert.equal(widthKept(27.4, 1, 2560, em), '8.9');
  assert.equal(widthKept(80, 0.5, 2560, em), '17.7');
  // One drawn as wide as it is set stays so, also where its pixels round it.
  assert.equal(widthKept(13, 1, 13 * 43.2, 43.2), null);
  assert.equal(widthKept(13, 1, 561, 43.2), null);
  assert.equal(widthKept(13, 1, 562, 43.2), null);
  assert.equal(widthKept(13, 0, 562, 43.2), null);
});
