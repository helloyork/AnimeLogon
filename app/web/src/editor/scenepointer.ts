// The pointer on the layers of the project's picture: what it is over, what a press picks, and dragging, sizing
// and turning what is selected. Where the layers are comes with each frame (media.tsx SceneFrames); what can be
// seen at a point is the native side's to say, so a press that is not inside what is selected already waits for
// its answer, a drag meanwhile losing nothing: each step says where the pointer began and where it is.
import { getState, select, setState } from '../store';
import { pv } from '../preview';
import type { LayerPlaces, ProjectScene } from '../types';
import { keyedAt, mayPlace } from './keying';
import { askHit, chosen, findLayer, groundOf, isGround, liveEdits, outermost, scene, type Edit } from './scene';
import { inside, mix, picks, quadOf, snapBox, snapPoint, spanOf, within, type Line, type Point, type Quad, type Span } from './scenesnap';

/* --- where the layers are --- */
let places: LayerPlaces = {};
const listeners = new Set<() => void>();
export const tell = () => listeners.forEach(f => f());
export function setPlaces(p: LayerPlaces) {
  places = p;
  tell();
}
export function onPlaces(f: () => void) {
  listeners.add(f);
  return () => { listeners.delete(f); };
}
export interface Size { width: number; height: number }
// A layer's box: as it is drawn, or as it is without what moves it, which is what a drag changes.
export function boxOf(id: string, size: Size, moving = false): Quad | null {
  const p = places[id], c = moving ? p?.now : p?.rest;
  return c ? quadOf(c, size.width, size.height) : null;
}
// Where a point of the stage is in the layer's box, in parts of it, as it is in the frame shown.
const fine = (v: number) => +v.toFixed(5);
export function inBox(layer: string, p: Point, size: Size): number[] | null {
  const q = boxOf(layer, size, true), at = q && within(q, p);
  return at ? [fine(at.x), fine(at.y)] : null;
}
// Where the joints of a layer's bones are in the frame shown (types.ts LayerPlace).
export const jointsOf = (id: string) => places[id]?.joints;
export const framesOf = (id: string) => places[id]?.frames;
export function pivotOf(id: string, size: Size): Point | null {
  const p = places[id]?.pivot;
  return p ? { x: p[0] * size.width, y: p[1] * size.height } : null;
}
// Whether it covers what it is in, and so has no place of its own to be dragged to.
export function fills(id: string): boolean {
  const l = findLayer(id)?.layer, a = l?.attributes;
  return !a || a.full === 'true' || ((l.kind === 'fill' || l.kind === 'particles') && !(a.width && a.height));
}

/* --- what is said on the stage during a drag --- */
export interface Doing { lines: Line[]; why: string; at: Point }
let doing: Doing | null = null;
export const nowDoing = () => doing;
function say(d: Doing | null) {
  doing = d;
  tell();
}

/* --- pointing --- */
// One question at a time; the latest place is asked about next.
let asking = false, next: { p: Point; size: Size } | null = null, wanted = false;
export function pointAtStage(p: Point | null, size: Size, found: (id: string | null) => void) {
  wanted = !!p;
  if (!p) return;
  next = { p, size };
  if (asking) return;
  const go = async () => {
    const q = next!;
    next = null;
    asking = true;
    const ids = await hitsAt(q.p, q.size);
    asking = false;
    if (next) return void go();
    if (wanted) found(ids[0] ?? null);
  };
  go();
}
// What was under the pointer where it was last, for a press that follows at once: it need not ask again, and a drag
// starts with its first step.
const FRESH_MS = 600;
let seen: { p: Point; size: Size; of: ProjectScene; layers: string[]; at: number } | null = null;
async function hitsAt(p: Point, size: Size): Promise<string[]> {
  const s = scene();
  if (!s) return [];
  const known = seen && seen.of === s && seen.size.width === size.width && Math.hypot(seen.p.x - p.x, seen.p.y - p.y) < 2 && performance.now() - seen.at < FRESH_MS;
  const layers = known ? seen!.layers : await askHit(p.x / size.width, p.y / size.height);
  if (!known) seen = { p, size, of: s, layers, at: performance.now() };
  return scene() ? picks(scene()!, layers, getState().inGroup, groundOf()?.id) : [];
}
export const pickedAt = hitsAt;

/* --- a press --- */
export interface Press { p: Point; size: Size; event: PointerEvent; count: number }
// How near a line a box is drawn to it, and how far the pointer goes before it is a drag, in pixels.
const REACH = 6, START = 3;

// A press on the stage where no component is: it picks, and goes on as a drag of what it picked. A press in what
// is selected holds that, whatever is over it, and picks only if it is let go without a drag. Quick presses at
// one place go on to what is under; into a group, a double click.
let run: string[] = [], at = 0;
export function press({ p, size, event, count }: Press) {
  const s = scene();
  if (!s) return select(null);
  const add = event.ctrlKey || event.shiftKey || event.metaKey;
  const now = chosen().filter(id => !fills(id));
  const held = !add && count === 1 && now.some(id => { const q = boxOf(id, size, true); return !!q && inside(q, p); });
  const under = hitsAt(p, size);
  const pick = async (): Promise<string[]> => {
    const ids = await under;
    if (add) {
      const id = ids[0];
      if (!id) return [];
      const was = chosen(), all = was.includes(id) ? was.filter(x => x !== id) : [...was, id];
      select(all[0] ?? null, null, all.slice(1));
      return all.includes(id) ? all : [];
    }
    let id: string | undefined = ids[0];
    if (count > 1 && id) {
      const inst = getState().sel.inst;
      // Into the group under the pointer.
      if (count === 2 && inst && findLayer(inst)?.layer.kind === 'group' && ids.includes(inst)) {
        setState({ inGroup: inst });
        run = picks(scene()!, await askHit(p.x / size.width, p.y / size.height), inst, groundOf()?.id);
        at = 0;
        id = run[0];
      } else {
        if (run.join() !== ids.join()) {
          run = ids;
          at = Math.max(0, ids.indexOf(inst ?? ''));
        }
        at = (at + 1) % run.length;
        id = run[at];
      }
    } else {
      run = ids;
      at = 0;
    }
    // Outside the group gone into, one is out of it.
    const { inGroup } = getState();
    if (inGroup && !(id && findLayer(id)?.groups.some(g => g.id === inGroup))) setState({ inGroup: null });
    if (!chosen().includes(id ?? '') || count > 1) select(id ?? null);
    return id ? chosen() : [];
  };
  if (held) dragLayers(now, p, size, event, () => void pick());
  else {
    const picked = pick();
    dragLayers(picked, p, size, event, () => {});
  }
}

const others = (ids: string[], size: Size): Span[] => {
  const moving = new Set(ids), out: Span[] = [{ left: 0, top: 0, right: size.width, bottom: size.height }];
  const k = pv.width ? size.width / pv.width : 0;
  // The components' panels, as components are drawn to each other, and the other layers.
  for (const b of pv.bounds) if (b.instance !== 'wallpaper' && /^p\d+$/.test(b.key)) out.push({ left: b.left * k, top: b.top * k, right: b.right * k, bottom: b.bottom * k });
  const inner = (id: string) => findLayer(id)?.groups.some(g => moving.has(g.id)), round = new Set(ids.flatMap(id => findLayer(id)?.groups.map(g => g.id) ?? []));
  for (const id of Object.keys(places)) {
    if (moving.has(id) || round.has(id) || places[id].hidden || inner(id) || fills(id)) continue;
    const q = boxOf(id, size);
    if (q) out.push(spanOf(q));
  }
  return out;
};

// Follows the pointer from a press until it is let go or Esc puts everything back. `start` is called once it has
// moved far enough to be a drag; a press that never does ends in `click`.
function follow(event: PointerEvent, p: Point, start: () => Promise<((to: Point, e: PointerEvent) => void) | null> | ((to: Point, e: PointerEvent) => void) | null, end: (cancelled: boolean) => void, click: () => void) {
  let moved = false, over = false, dropped = false, step: ((to: Point, e: PointerEvent) => void) | null = null, last: [Point, PointerEvent] | null = null;
  const move = (e: PointerEvent) => {
    const to = { x: p.x + e.clientX - event.clientX, y: p.y + e.clientY - event.clientY };
    last = [to, e];
    if (!moved) {
      if (Math.hypot(to.x - p.x, to.y - p.y) < START) return;
      moved = true;
      Promise.resolve(start()).then(f => {
        if (dropped) return;
        step = f;
        if (f && last) f(...last);
        if (over) finish(false);
      });
      return;
    }
    step?.(to, e);
  };
  const finish = (cancelled: boolean) => {
    if (step || cancelled) end(cancelled);
    say(null);
  };
  const up = (e: Event) => {
    if (e instanceof KeyboardEvent && e.key !== 'Escape') return;
    e.stopPropagation();
    window.removeEventListener('pointermove', move);
    window.removeEventListener('pointerup', up);
    window.removeEventListener('pointercancel', up);
    window.removeEventListener('keydown', up, true);
    over = true;
    dropped = e.type !== 'pointerup';
    if (!moved) {
      if (!dropped) click();
    } else if (step || dropped) finish(dropped);
  };
  window.addEventListener('pointermove', move);
  window.addEventListener('pointerup', up);
  window.addEventListener('pointercancel', up);
  window.addEventListener('keydown', up, true);
}

const fraction = (p: Point, size: Size) => [+(p.x / size.width).toFixed(6), +(p.y / size.height).toFixed(6)];
// A gesture's edits, with what refuses them said at the pointer.
function gesture() {
  const live = liveEdits(why => { if (doing) say({ ...doing, why }); });
  return { step: live.step, end: (cancelled: boolean) => void (cancelled ? live.cancel() : live.end()) };
}

function dragLayers(which: string[] | Promise<string[]>, p: Point, size: Size, event: PointerEvent, click: () => void) {
  let g: ReturnType<typeof gesture> | null = null, ids: string[] = [];
  const edit = (to: Point): Edit[] => [{ do: 'drag', ids, from: fraction(p, size), to: fraction(to, size), ...keyedAt() }];
  follow(event, p, async () => {
    ids = outermost(await which).filter(id => !isGround(id));
    if (!ids.length || !mayPlace(ids, ['x', 'y'])) return null;
    g = gesture();
    const boxes = ids.map(id => boxOf(id, size)).filter((q): q is Quad => !!q), span = boxes.length ? spanOf(boxes.flat()) : null, lines = others(ids, size);
    return (to, e) => {
      let dx = to.x - p.x, dy = to.y - p.y;
      // Shift keeps to the way it has gone farther; Ctrl drags without snapping.
      if (e.shiftKey) {
        if (Math.abs(dx) >= Math.abs(dy)) dy = 0;
        else dx = 0;
      }
      const snap = span && !e.ctrlKey ? snapBox({ left: span.left + dx, right: span.right + dx, top: span.top + dy, bottom: span.bottom + dy }, lines, REACH) : { dx: 0, dy: 0, lines: [] };
      if (e.shiftKey && !dy) snap.dy = 0;
      if (e.shiftKey && !dx) snap.dx = 0;
      const end = { x: p.x + dx + snap.dx, y: p.y + dy + snap.dy };
      say({ lines: snap.lines, why: doing?.why ?? '', at: to });
      g!.step(edit(end));
    };
  }, cancelled => g?.end(cancelled), click);
}

// A handle of the box round the one layer selected: a side, a corner, or the one that turns it.
export function pressHandle(handle: string, p: Point, size: Size, event: PointerEvent) {
  const id = chosen()[0], q = id ? boxOf(id, size) : null;
  if (!id || !q || !mayPlace([id], handle === 'turn' ? ['rotation'] : ['x', 'y', 'width', 'height'])) return;
  const g = gesture(), upright = Math.abs(q[1].y - q[0].y) < 0.5 && Math.abs(q[3].x - q[0].x) < 0.5;
  if (handle === 'turn') {
    const turn = (to: Point, step: number): Edit[] => [{ do: 'turn', id, from: fraction(p, size), to: fraction(to, size), ...(step ? { step } : {}), ...keyedAt() }];
    follow(event, p, () => (to, e) => {
      say({ lines: [], why: doing?.why ?? '', at: to });
      g.step(turn(to, e.shiftKey ? 15 : 0));
    }, g.end, () => {});
    return;
  }
  // Corners keep its shape, with Shift they do not; with Alt its middle stays.
  const corner = handle.length === 2, lines = others([id], size);
  const size_ = (to: Point, e: PointerEvent): Edit[] => [{ do: 'size', id, handle, from: fraction(p, size), to: fraction(to, size), keep: corner && !e.shiftKey, middle: e.altKey, ...keyedAt() }];
  const held = handlePoint(q, handle);
  follow(event, p, () => (to, e) => {
    const off = { x: to.x - p.x, y: to.y - p.y }, h = { x: held.x + off.x, y: held.y + off.y };
    const keep = corner && !e.shiftKey;
    const snap = upright && !e.ctrlKey ? snapPoint(h, /[ew]/.test(handle), /[ns]/.test(handle) && !keep, lines, REACH) : { dx: 0, dy: 0, lines: [] };
    say({ lines: snap.lines, why: doing?.why ?? '', at: to });
    g.step(size_({ x: to.x + snap.dx, y: to.y + snap.dy }, e));
  }, g.end, () => {});
}
export const HANDLES = ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w'] as const;
export function handlePoint(q: Quad, handle: string): Point {
  const corners: Record<string, Point> = { nw: q[0], ne: q[1], se: q[2], sw: q[3] };
  const sides: Record<string, [Point, Point]> = { n: [q[0], q[1]], e: [q[1], q[2]], s: [q[2], q[3]], w: [q[3], q[0]] };
  return corners[handle] ?? mix(...sides[handle]);
}

// A value dragged on the stage from `p`: `at` says what it is with the pointer somewhere, null for no change, and
// `put` how it is written.
export function dragValue(p: Point, event: PointerEvent, put: (value: string) => Edit[], at: (to: Point, e: PointerEvent) => string | null, done = () => {}) {
  const g = gesture();
  follow(event, p, () => (to, e) => {
    const value = at(to, e);
    if (value !== null) g.step(put(value));
  }, cancelled => {
    g.end(cancelled);
    done();
  }, done);
}
// The point an effect starts from, dragged in its layer's box.
export function pressPoint(layer: string, effect: string, name: string, p: Point, size: Size, event: PointerEvent) {
  const q = boxOf(layer, size, true);
  if (!q) return;
  const one = (v: number) => Math.round(Math.min(1, Math.max(0, v)) * 1000) / 1000;
  dragValue(p, event, value => [{ do: 'effectSet', effect, values: { [name]: value } }], to => {
    const at = within(q, to);
    return at && `${one(at.x)} ${one(at.y)}`;
  });
}

/* --- the arrow keys --- */
let nudge: { g: ReturnType<typeof gesture>; ids: string; x: number; y: number; timer: number } | null = null;
// The layers selected moved by so much of the stage, steps in quick succession being one step to undo. False when
// none of them can be.
// How far one of the picture's pixels is, across and down, in fractions of the frame: from where the picture the
// project began with lies, so that a nudge by the arrow keys is a pixel of it, as in an image editor. Null where there is
// no such picture or it is not placed yet.
export function pixelStep(): { x: number; y: number } | null {
  const s = scene(), first = s && (groundOf(s) ?? s.layers.find(l => l.kind === 'layer'));
  const picture = first && s!.assets.find(a => a.id === first.attributes.source), c = first && places[first.id]?.rest;
  if (!picture?.width || !picture.height || !c) return null;
  const across = Math.hypot(c[2] - c[0], c[3] - c[1]), down = Math.hypot(c[6] - c[0], c[7] - c[1]);
  return across > 0 && down > 0 ? { x: across / picture.width, y: down / picture.height } : null;
}
export function nudgeLayers(dx: number, dy: number): boolean {
  const ids = outermost(chosen()).filter(id => !isGround(id));
  if (!ids.length) return false;
  if (!nudge && !mayPlace(ids, ['x', 'y'])) return true;
  if (nudge && nudge.ids !== ids.join()) endNudge();
  nudge ??= { g: gesture(), ids: ids.join(), x: 0, y: 0, timer: 0 };
  nudge.x += dx;
  nudge.y += dy;
  say({ lines: [], why: '', at: { x: 0, y: 0 } });
  nudge.g.step([{ do: 'drag', ids, from: [0.5, 0.5], to: [+(0.5 + nudge.x).toFixed(6), +(0.5 + nudge.y).toFixed(6)], ...keyedAt() }]);
  clearTimeout(nudge.timer);
  nudge.timer = window.setTimeout(endNudge, 600);
  return true;
}
export function endNudge() {
  if (!nudge) return;
  clearTimeout(nudge.timer);
  nudge.g.end(false);
  nudge = null;
  say(null);
}
