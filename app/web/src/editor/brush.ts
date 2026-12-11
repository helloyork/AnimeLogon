// The brush over the stage, whichever tool paints with it: where it is and how large, how it follows the pointer, the
// drag with Alt that sizes it, and where a stroke ended, for one with Shift to go straight on from. What a stroke does
// is with its tool: areas (areapointer.ts) and the weights of bones (weightbrush.ts). It is drawn by BrushPen.tsx.
import { boxOf, tell, type Size } from './scenepointer';
import type { Point } from './scenesnap';

/* --- following the pointer --- */
// From a press until its button is let go. Esc ends it too: then it is cancelled, and Esc does nothing else.
export function track(event: PointerEvent, step: (by: Point, e: PointerEvent) => void, end: (cancelled: boolean) => void) {
  const held = [1, 4, 2][event.button] ?? 1;
  const stop = (cancelled: boolean) => {
    window.removeEventListener('pointermove', move);
    window.removeEventListener('pointerup', up);
    window.removeEventListener('pointercancel', cancel);
    window.removeEventListener('keydown', key, true);
    end(cancelled);
    tell();
  };
  const move = (e: PointerEvent) => {
    // Let go while another button is down, it is a move and no pointerup.
    if (!(e.buttons & held)) return stop(false);
    const all = e.getCoalescedEvents?.() ?? [];
    (all.length ? all : [e]).forEach(c => step({ x: c.clientX - event.clientX, y: c.clientY - event.clientY }, c));
    tell();
  };
  const up = () => stop(false), cancel = () => stop(true);
  const key = (e: KeyboardEvent) => {
    if (e.key !== 'Escape') return;
    e.stopPropagation();
    stop(true);
  };
  window.addEventListener('pointermove', move);
  window.addEventListener('pointerup', up);
  window.addEventListener('pointercancel', cancel);
  window.addEventListener('keydown', key, true);
}

/* --- the pen --- */
let at: Point | null = null, opposite = false;
export const penAt = () => at;
// Whether the press that is followed does the opposite of what the tool is set to.
export const turned = () => opposite;
// Whether Alt is held, which makes a click of the picking tool leave out instead of add: the pen says so before the press.
let alt = false;
export const altHeld = () => alt;
const watchAlt = (e: KeyboardEvent) => {
  if (e.altKey === alt) return;
  alt = e.altKey;
  tell();
};
window.addEventListener('keydown', watchAlt, true);
window.addEventListener('keyup', watchAlt, true);
window.addEventListener('blur', () => { if (alt) { alt = false; tell(); } });
export function pointPen(p: Point | null) {
  at = p;
  tell();
}
// A brush's size is its radius as a part of the layer's longer side; this is the radius on the stage.
export function penRadius(layer: string, stage: Size, size: number): number {
  const q = boxOf(layer, stage, true);
  return q ? size * Math.max(Math.hypot(q[1].x - q[0].x, q[1].y - q[0].y), Math.hypot(q[3].x - q[0].x, q[3].y - q[0].y)) : 0;
}
// The pen goes with the pointer from a press at `p`.
export function followPen(p: Point, event: PointerEvent, other: boolean, step: (to: Point, e: PointerEvent) => void, end: (cancelled: boolean) => void) {
  at = p;
  opposite = other;
  track(event, (by, e) => step(at = { x: p.x + by.x, y: p.y + by.y }, e), cancelled => {
    opposite = false;
    end(cancelled);
  });
  tell();
}

/* --- its size --- */
export interface Sizes { least: number; most: number }
export const sized = (size: number, by: number, s: Sizes) => +Math.min(s.most, Math.max(s.least, size * by)).toFixed(5);
// Alt and a drag: to the right larger, and upwards softer where the brush has a softness. It stays where it was pressed.
export function pressSize(p: Point, event: PointerEvent, from: { size: number; softness?: number }, sizes: Sizes, set: (to: { size: number; softness?: number }) => void) {
  const { size, softness } = from;
  followPen(p, event, false, to => {
    const y = p.y - to.y, off = Math.abs(y) > 12 ? (y - Math.sign(y) * 12) / 200 : 0;
    at = p;
    set({ size: sized(size, Math.exp((to.x - p.x) / 120), sizes), ...(softness === undefined ? {} : { softness: +Math.min(1, Math.max(0, softness + off)).toFixed(2) }) });
  }, () => {});
}

/* --- where the last stroke ended --- */
// `on` names what was painted, `place` is in the layer.
let ended: { on: string; place: number[] } | null = null;
export const endedAt = (on: string) => (ended?.on === on ? ended.place : null);
export const endAt = (on: string, place: number[] | null) => { ended = place && { on, place }; };
