// The pointer with the tools that make an area (areatool.ts): clicks and a box that pick, strokes that paint and
// erase. The native side has the area and changes it (app/src/host_area.cpp); it says which part of it is another,
// and that part is fetched, one at a time, for the marks (AreaMarks.tsx) to show.
import { ORIGIN, send } from '../native';
import { newGesture } from '../preview';
import { toast } from '../store';
import { areaRef, areaSize, areaTool, LEAST, MOST, setAreaTool, working, type AreaRef } from './areatool';
import { ask, hearArea } from './scene';
import { boxOf, onPlaces, tell, type Size } from './scenepointer';
import { within, type Point, type Quad } from './scenesnap';

/* --- the area as it is --- */
type Part = [number, number, number, number];
export interface Shown { on: string; chosen: boolean; width: number; height: number; empty: boolean }
let shown: Shown | null = null, dirty: Part | null = null, fetching = false, bytesOf = new Uint8Array();
export const areaShown = () => shown;
// Whoever draws it: the bytes of a part of it, or of none when there is no area.
type Take = (s: Shown, part: Part, bytes: Uint8Array) => void;
let take: Take | null = null;
const listeners = new Set<() => void>();
export const onArea = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
hearArea(m => {
  const was = shown, { on, chosen, width, height, empty, part } = m;
  shown = on ? { on, chosen, width, height, empty } : null;
  const other = !was || was.on !== on || was.chosen !== chosen || was.width !== width || was.height !== height;
  if (other) bytesOf = new Uint8Array();
  if (!width) dirty = null;
  else if (other) dirty = [0, 0, width, height];
  else if (part[0] < part[2]) dirty = dirty ? [Math.min(dirty[0], part[0]), Math.min(dirty[1], part[1]), Math.max(dirty[2], part[2]), Math.max(dirty[3], part[3])] : part;
  if (other || was.empty !== empty) listeners.forEach(f => f());
  tell();
  void pump();
});
async function pump() {
  if (fetching) return;
  fetching = true;
  while (dirty && shown && take) {
    const s = shown, p = dirty;
    dirty = null;
    const bytes = await fetch(`${ORIGIN}area.bin?${p.join()}`, { cache: 'no-store' }).then(r => r.arrayBuffer()).catch(() => null);
    // Another one meanwhile: all of that is to come.
    if (!bytes || bytes.byteLength !== (p[2] - p[0]) * (p[3] - p[1]) || shown?.width !== s.width || shown.height !== s.height) continue;
    const part = new Uint8Array(bytes), across = p[2] - p[0];
    if (bytesOf.length !== s.width * s.height) bytesOf = new Uint8Array(s.width * s.height);
    for (let y = p[1]; y < p[3]; y++) bytesOf.set(part.subarray((y - p[1]) * across, (y - p[1] + 1) * across), y * s.width + p[0]);
    take?.(shown, p, part);
    tell();
  }
  fetching = false;
}
// The area worked on, from now on; without one, none.
export function workOn(ref: AreaRef | null, by: Take | null) {
  take = by;
  if (!ref) shown = dirty = null;
  send('projectArea', ref ? { on: ref.on, chosen: ref.chosen, ...areaSize(ref) } : { on: '', chosen: false });
}

/* --- where the pointer is --- */
let at: Point | null = null, box: { from: Point; to: Point } | null = null, clicked: { x: number; y: number; inside: boolean }[] = [], opposite = false;
export const penAt = () => at;
export const boxDrawn = () => box;
// Clicks the native side has not answered yet, in the picture.
export const pending = () => clicked;
// Whether the press is the other way round: the right button, or Alt where that picks.
export const turned = () => opposite;
export function pointArea(p: Point | null) {
  at = p;
  tell();
}
const side = (q: Quad) => Math.max(Math.hypot(q[1].x - q[0].x, q[1].y - q[0].y), Math.hypot(q[3].x - q[0].x, q[3].y - q[0].y));
export function areaRadius(layer: string, size: Size): number {
  const q = boxOf(layer, size, true);
  return q ? areaTool().size * side(q) : 0;
}

function follow(event: PointerEvent, step: (e: PointerEvent) => void, end: () => void) {
  const move = (e: PointerEvent) => {
    const all = e.getCoalescedEvents?.() ?? [];
    (all.length ? all : [e]).forEach(step);
    tell();
  };
  const over = (e: PointerEvent) => {
    if (e.type === 'pointerup' && e.button !== event.button) return;
    window.removeEventListener('pointermove', move);
    window.removeEventListener('pointerup', over);
    window.removeEventListener('pointercancel', over);
    opposite = false;
    end();
    tell();
  };
  window.addEventListener('pointermove', move);
  window.addEventListener('pointerup', over);
  window.addEventListener('pointercancel', over);
}

// Where the layer is comes with the first frame, up to a second after a picture was made into a scene: what is
// pressed before that waits for it.
const placed = (layer: string, size: Size) => new Promise<Quad | null>(go => {
  const now = boxOf(layer, size, true);
  if (now) return go(now);
  const stop = onPlaces(() => {
    const q = boxOf(layer, size, true);
    if (q) done(q);
  });
  const late = setTimeout(() => done(null), 5000);
  const done = (q: Quad | null) => { stop(); clearTimeout(late); go(q); };
});

/* --- picking --- */
const START = 5;  // how far the pointer goes before it is a box, in pixels
export async function pickAt(ref: AreaRef, p: Point, size: Size, inside: boolean) {
  const q = await placed(ref.layer.id, size), u = q && within(q, p);
  if (!u || u.x < 0 || u.y < 0 || u.x > 1 || u.y > 1) return;
  const c = { x: u.x, y: u.y, inside };
  clicked = [...clicked, c];
  tell();
  await working('projectPick', { on: ref.on, chosen: ref.chosen, ...c });
  clicked = clicked.filter(x => x !== c);
  tell();
}
// What a click there does: what is in the area already is left out again.
export function adds(ref: AreaRef, p: Point, size: Size): boolean {
  const q = boxOf(ref.layer.id, size, true), u = q && within(q, p), s = shown;
  if (!u || !s || s.empty || s.on !== ref.on || s.chosen !== ref.chosen || !(u.x >= 0 && u.y >= 0 && u.x < 1 && u.y < 1)) return true;
  return !(bytesOf[Math.floor(u.y * s.height) * s.width + Math.floor(u.x * s.width)] > 127);
}
let pressed = { x: 0, y: 0, t: -Infinity };
function pressPick(ref: AreaRef, p: Point, size: Size, event: PointerEvent) {
  const plain = event.button === 0 && !event.altKey;
  // The second of a double click would take back the first.
  const twice = plain && event.timeStamp - pressed.t < 400 && Math.hypot(event.clientX - pressed.x, event.clientY - pressed.y) < START;
  pressed = { x: event.clientX, y: event.clientY, t: twice || !plain ? -Infinity : event.timeStamp };
  let drawn = false;
  opposite = !plain;
  follow(event, e => {
    const to = { x: p.x + e.clientX - event.clientX, y: p.y + e.clientY - event.clientY };
    at = to;
    drawn ||= plain && Math.hypot(to.x - p.x, to.y - p.y) >= START;
    if (drawn) box = { from: p, to };
  }, async () => {
    const b = box;
    box = null;
    if (!drawn) return twice ? undefined : void pickAt(ref, p, size, plain && adds(ref, p, size));
    const q = await placed(ref.layer.id, size);
    const c = q && b && [b.from, { x: b.to.x, y: b.from.y }, b.to, { x: b.from.x, y: b.to.y }].map(x => within(q, x)!);
    if (!c) return;
    const span = (v: number[]) => [Math.max(0, Math.min(...v)), Math.min(1, Math.max(...v))], [l, r] = span(c.map(x => x.x)), [t, d] = span(c.map(x => x.y));
    if (r > l && d > t) void working('projectPick', { on: ref.on, chosen: ref.chosen, box: [l, t, r, d] });
  });
}

/* --- strokes --- */
// The points of a stroke go over as they come, those that came since the last once that is answered. One begun
// before the last is all over waits for it. With `on`, it goes straight on from where that ended.
let last: { on: string; chosen: boolean; place: number[] } | null = null, before: Promise<unknown> = Promise.resolve();
function stroke(ref: AreaRef, size: Size, erase: boolean, on = false) {
  const t = areaTool(), gesture = newGesture();
  const how = { on: ref.on, chosen: ref.chosen, gesture, erase, radius: t.size, softness: t.softness, strength: t.strength, keep: t.keep ? 0.6 : 0, ...areaSize(ref) };
  // On the stage while the layer's place there is not known, and in the layer from then on.
  type At = { p: Point; q: Quad | null; pressure: number };
  let points: At[] = [], over = false, begun = false, wake: (() => void) | null = null;
  const run = async () => {
    const first = await placed(ref.layer.id, size);
    if (!first) return;
    for (let live = true; live;) {
      if (!points.length && !over) await new Promise<void>(go => { wake = go; });
      const now: number[] = [];
      for (const { p, q, pressure } of points) {
        const u = within(q ?? first, p);
        if (!u) continue;
        const place = [+u.x.toFixed(6), +u.y.toFixed(6)];
        if (on && !begun && !now.length && last?.on === ref.on && last.chosen === ref.chosen) now.push(...last.place, pressure);
        now.push(...place, pressure);
        last = { on: ref.on, chosen: ref.chosen, place };
      }
      points = [];
      live = !over;
      const a = await ask('projectBrush', { ...how, points: now, begins: !begun, live });
      begun = true;
      if (a.ok) continue;
      if (a.why) toast(a.why);
      return;
    }
  };
  before = before.then(run, run);
  const go = () => { wake?.(); wake = null; };
  return {
    add(p: Point, pressure: number) {
      points.push({ p, q: boxOf(ref.layer.id, size, true), pressure });
      go();
    },
    end() {
      over = true;
      go();
    },
  };
}
const pressureOf = (e: PointerEvent) => (e.pointerType === 'pen' ? Math.max(0.02, +e.pressure.toFixed(3)) : 1);
function pressStroke(ref: AreaRef, p: Point, size: Size, event: PointerEvent) {
  opposite = event.button === 2;
  const s = stroke(ref, size, (areaTool().way === 'erase') !== opposite, event.shiftKey);
  s.add(p, pressureOf(event));
  follow(event, e => {
    at = { x: p.x + e.clientX - event.clientX, y: p.y + e.clientY - event.clientY };
    s.add(at, pressureOf(e));
  }, () => s.end());
}
// One dab by the keyboard.
export function dabArea(ref: AreaRef, p: Point, size: Size, erase: boolean) {
  const s = stroke(ref, size, erase);
  s.add(p, 1);
  s.end();
}
// Alt and a drag: to the right larger, upwards softer. The brush stays where it was pressed.
function pressSize(p: Point, event: PointerEvent) {
  const t = areaTool(), from = { size: t.size, softness: t.softness };
  follow(event, e => {
    const x = e.clientX - event.clientX, y = event.clientY - e.clientY;
    at = p;
    setAreaTool({ size: +Math.min(MOST, Math.max(LEAST, from.size * Math.exp(x / 120))).toFixed(5), softness: +Math.min(1, Math.max(0, from.softness + (Math.abs(y) > 12 ? (y - Math.sign(y) * 12) / 200 : 0))).toFixed(2) });
  }, () => {});
}

export function pressArea(p: Point, size: Size, event: PointerEvent) {
  const ref = areaRef(), t = areaTool();
  if (!ref || (event.button !== 0 && event.button !== 2)) return;
  at = p;
  if (t.way === 'pick') pressPick(ref, p, size, event);
  else if (event.altKey) pressSize(p, event);
  else pressStroke(ref, p, size, event);
  tell();
}
