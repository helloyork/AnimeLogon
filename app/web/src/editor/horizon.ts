// The horizon of the water effect: a line across a layer, written as how far down the layer it is at its left and
// at its right side. Which part of it is on the stage, where its two handles are, and what dragging makes of it.
import { pointAt, type Point, type Quad } from './scenesnap';

export type Horizon = [number, number];
// What the format takes.
const LOW = -1, HIGH = 2;
const bound = (v: number) => Math.round(Math.min(HIGH, Math.max(LOW, v)) * 10000) / 10000;

export function readHorizon(value: string): Horizon {
  const [left, right] = value.split(' ').map(Number);
  return [Number.isFinite(left) ? left : 0.5, Number.isFinite(right) ? right : 0.5];
}
export const writeHorizon = ([left, right]: Horizon) => `${bound(left)} ${bound(right)}`;
export const heightAt = ([left, right]: Horizon, u: number) => left + (right - left) * u;

// The part of the line that is on the stage, from 0 at the layer's left side to 1 at its right; all of it when none
// is, as with a horizon above the picture.
function seen(q: Quad, h: Horizon, width: number, height: number): [number, number] {
  const a = pointAt(q, 0, h[0]), b = pointAt(q, 1, h[1]);
  let from = 0, to = 1;
  for (const [start, by, end] of [[a.x, b.x - a.x, width], [a.y, b.y - a.y, height]]) {
    if (Math.abs(by) < 1e-6) {
      if (start < 0 || start > end) return [0, 1];
      continue;
    }
    const one = -start / by, other = (end - start) / by;
    from = Math.max(from, Math.min(one, other));
    to = Math.min(to, Math.max(one, other));
  }
  return to - from > 1e-3 ? [from, to] : [0, 1];
}
// Where along it the two handles are: well inside its ends, so that they are easy to take hold of.
export function gripsOf(q: Quad, h: Horizon, width: number, height: number): [number, number] {
  const [from, to] = seen(q, h, width, height);
  return [from + (to - from) * 0.15, to - (to - from) * 0.15];
}
// A handle of a line off the stage waits at its edge.
export const onStage = (p: Point, width: number, height: number): Point => ({ x: Math.min(width - 12, Math.max(12, p.x)), y: Math.min(height - 12, Math.max(12, p.y)) });

// One handle taken up or down the layer by so much, the other staying where it is. `level` draws it to the other's
// height from no farther than that.
export function tilted(h: Horizon, grips: [number, number], which: 0 | 1, by: number, level = 0): Horizon {
  const still = heightAt(h, grips[1 - which]);
  let moved = heightAt(h, grips[which]) + by;
  if (Math.abs(moved - still) <= level) moved = still;
  const slope = (moved - still) / (grips[which] - grips[1 - which]), left = still - slope * grips[1 - which];
  return [bound(left), bound(left + slope)];
}
// All of it, as far as the format goes.
export function shifted([left, right]: Horizon, by: number): Horizon {
  const most = Math.max(LOW - Math.min(left, right), Math.min(HIGH - Math.max(left, right), by));
  return [bound(left + most), bound(right + most)];
}
