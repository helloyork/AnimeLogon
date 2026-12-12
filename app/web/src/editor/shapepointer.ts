// The pointer on the shape that is selected of the layer the bone tool works on (bonetool.ts ShapeTool): strokes of the
// deform brush, and the vertices of the locked mesh picked, moved, scaled and turned. A shape is edited as it looks at
// its whole weight, with the bones at rest (app/src/rigpaint.h). While a stroke or a drag goes on, the native side is
// asked what would come of it so far, one question at a time, which the stage and the mesh show; let go, it becomes one
// step. Nothing of it is in the page's state until then: the marks (ShapeMarks.tsx) are drawn from here.
import { useSyncExternalStore } from 'react';
import { newGesture } from '../preview';
import type { SceneLayer } from '../types';
import { inBox } from './bonepointer';
import { boneTool, setBoneTool } from './bonetool';
import { endAt, endedAt, followPen, penRadius, pressSize, sized, track } from './brush';
import { pressRepair, repairBrush } from './eyeslids';
import { pressEyes } from './eyespointer';
import { meshShown, placesOf, showSculpted } from './MeshMarks';
import { bend, boneLayer } from './rig';
import { askSculpt, scene, sceneLayer, type Edit } from './scene';
import { boxOf, tell, type Size } from './scenepointer';
import { pointAt, type Point } from './scenesnap';
import { combine, dragEdit, dragOf, inRect, nearestVertex, onStage, spanOfPicked, type DragKind, type Picking } from './shapemath';

/* --- the vertices picked --- */
let picked: { layer: string; shape: string; list: number[] } = { layer: '', shape: '', list: [] };
const listeners = new Set<() => void>();
export const pickedOf = (layer: string, shape: string | null) => (picked.layer === layer && picked.shape === shape ? picked.list : []);
export const usePicked = () => useSyncExternalStore(f => { listeners.add(f); return () => { listeners.delete(f); }; }, () => picked);
export function pickVertices(layer: string, shape: string, list: number[]) {
  picked = { layer, shape, list };
  listeners.forEach(f => f());
  tell();
}

// Where the vertices are on the stage now, with the shape at its whole weight; null without the mesh.
export function stagePlaces(layer: string, shape: string, size: Size): Float32Array | null {
  const mesh = meshShown(), q = boxOf(layer, size, true);
  return mesh && mesh.layer === layer && q ? onStage(placesOf(mesh, shape), q) : null;
}

/* --- showing what would come of it --- */
// The edit made last of what is going on, and whether one is being asked about: the next is asked once that is answered.
let wanted: { layer: string; shape: string; edit: Edit } | null = null, asking = false;
async function show() {
  if (asking) return;
  asking = true;
  while (wanted) {
    const w = wanted;
    const a = await askSculpt(w.layer, [w.edit]);
    if (wanted === w) wanted = null;
    if (!a.why && a.moves) showSculpted(w.layer, w.shape, a.moves);
  }
  asking = false;
}
function preview(layer: string, shape: string, edit: Edit) {
  wanted = { layer, shape, edit };
  void show();
}
// Made, or given up: the stage shows the project again, which has it or not.
async function finish(layer: string, shape: string, edit: Edit | null, gesture = newGesture()) {
  wanted = null;
  while (asking) await new Promise(r => setTimeout(r, 4));
  const a = edit ? await bend(layer, [edit], gesture) : null;
  await askSculpt(layer, []);
  if (!a?.ok) showSculpted(layer, shape, null);
  return a;
}

/* --- the deform brush --- */
export const SCULPT_SIZES = { least: 0.003, most: 0.3 };
export const sizeSculpt = (by: number) => setBoneTool({ sculpt: { ...boneTool().sculpt, size: sized(boneTool().sculpt.size, by, SCULPT_SIZES) } });
// A push follows the pointer closely; the others are dabs a part of the radius apart, which one pass changes by the
// strength at the middle, whatever the number of them.
const PUSH_APART = 0.08, APART = 0.25, PASS = 4;
interface Stroke { layer: string; shape: string; kind: 'push' | 'smooth' | 'restore'; points: number[][]; sent: boolean }
let stroke: Stroke | null = null;
function sculpt(s: Stroke): Edit {
  const t = boneTool(), push = s.kind === 'push';
  return {
    do: 'sculpt', shape: s.shape, kind: s.kind, points: s.points, radius: t.sculpt.size, softness: t.sculpt.softness,
    strength: push ? t.sculpt.strength : t.sculpt.strength / PASS, ...(t.symmetric ? { axis: +t.axis.toFixed(5) } : {}),
  };
}
async function put(s: Stroke) {
  s.sent = true;
  await finish(s.layer, s.shape, sculpt(s));
  if (stroke === s) stroke = null;
}
// One dab by the keyboard, or a press that goes nowhere: a push has nowhere to go.
export function dabShape(layer: string, shape: string, p: Point, size: Size) {
  const t = boneTool(), here = inBox(layer, p, size);
  if (!here || stroke || t.shaping === 'push' || t.shaping === 'view' || t.shaping === 'vertices' || t.shaping === 'eyes') return;
  void put(stroke = { layer, shape, kind: t.shaping, points: Array.from({ length: PASS }, () => here), sent: false });
}
// With Shift a stroke goes straight on from where the last on the same shape ended.
function pressSculpt(layer: string, shape: string, p: Point, size: Size, event: PointerEvent) {
  const t = boneTool();
  if (event.altKey) return pressSize(p, event, { size: t.sculpt.size, softness: t.sculpt.softness }, SCULPT_SIZES, to => setBoneTool({ sculpt: { ...boneTool().sculpt, ...to } }));
  const kind = t.shaping, first = inBox(layer, p, size), box = boxOf(layer, size, true);
  if ((kind !== 'push' && kind !== 'smooth' && kind !== 'restore') || !first || !box || stroke) return;
  const name = `shape ${layer} ${shape}`, before = event.shiftKey ? endedAt(name) : null;
  const s: Stroke = stroke = { layer, shape, kind, points: [before ?? first], sent: false };
  const gap = Math.max(1, penRadius(layer, size, t.sculpt.size) * (kind === 'push' ? PUSH_APART : APART));
  let last = before ? pointAt(box, before[0], before[1]) : p, end = first;
  const go = (to: Point) => {
    const from = last, long = Math.hypot(to.x - from.x, to.y - from.y), n = Math.floor(long / gap);
    end = inBox(layer, to, size) ?? end;
    if (stroke !== s || !n) return;
    for (let i = 1; i <= n; i++) {
      last = { x: from.x + ((to.x - from.x) * gap * i) / long, y: from.y + ((to.y - from.y) * gap * i) / long };
      const place = inBox(layer, last, size);
      if (place) s.points.push(place);
    }
    preview(layer, shape, sculpt(s));
  };
  go(p);
  if (kind !== 'push') preview(layer, shape, sculpt(s));
  followPen(p, event, false, go, cancelled => {
    if (stroke !== s) return;
    if (cancelled) {
      stroke = null;
      void finish(layer, shape, null);
      return;
    }
    endAt(name, end);
    if (s.points.length === 1) {
      if (kind === 'push') {
        stroke = null;
        void finish(layer, shape, null);
        return;
      }
      s.points = Array.from({ length: PASS }, () => first);
    }
    void put(s);
  });
}

/* --- the vertices --- */
// How near a vertex a press takes it, in pixels of the stage; the handles of what is picked (ShapeMarks.tsx).
const REACH = 7, START = 3;
export type Handle = 'nw' | 'ne' | 'se' | 'sw' | 'turn';
// A rectangle being drawn to pick what is in it, on the stage.
let marquee: { layer: string; from: Point; to: Point } | null = null;
export const marqueeOf = (layer: string) => (marquee?.layer === layer ? marquee : null);
// A drag of the vertices going on, whose edit is shown before it is made.
let dragging = false;
export const dragged = () => dragging;

const pickingOf = (e: { shiftKey: boolean; altKey: boolean; ctrlKey: boolean }): Picking => (e.shiftKey ? 'add' : e.altKey || e.ctrlKey ? 'remove' : 'replace');
// The middle of what is picked as a place of the box, from its rectangle on the stage.
function middleOf(layer: string, places: Float32Array, list: number[], size: Size): Point | null {
  const span = spanOfPicked(places, list), at = span && inBox(layer, { x: (span.left + span.right) / 2, y: (span.top + span.bottom) / 2 }, size);
  return at ? { x: at[0], y: at[1] } : null;
}
function dragVertices(layer: string, shape: string, kind: DragKind, p: Point, size: Size, event: PointerEvent, opposite?: Point) {
  const list = pickedOf(layer, shape), mesh = meshShown(), places = stagePlaces(layer, shape, size), first = inBox(layer, p, size);
  if (!list.length || !mesh || !places || !first) return;
  // Scaled about the corner opposite the one held, turned about the middle.
  const aboutAt = opposite ? inBox(layer, opposite, size) : null, about = aboutAt ? { x: aboutAt[0], y: aboutAt[1] } : middleOf(layer, places, list, size);
  if (!about) return;
  const from = { x: first[0], y: first[1] }, units = { width: mesh.width, height: mesh.height };
  let edit: Edit | null = null;
  track(event, (by, e) => {
    if (!edit && Math.hypot(by.x, by.y) < START) return;
    const at = inBox(layer, { x: p.x + by.x, y: p.y + by.y }, size);
    if (!at) return;
    dragging = true;
    edit = dragEdit(shape, list, about, dragOf(kind, about, from, { x: at[0], y: at[1] }, units, e.shiftKey));
    preview(layer, shape, edit);
  }, cancelled => {
    dragging = false;
    if (!edit) return;
    void finish(layer, shape, cancelled ? null : edit);
  });
}
// A drag draws a rectangle that picks what is in it; a click picks the vertex under it, or on nothing lets go of them.
// `under`: the vertex pressed on, -1 for none.
function pressMarquee(layer: string, shape: string, under: number, p: Point, size: Size, event: PointerEvent) {
  const how = pickingOf(event), was = pickedOf(layer, shape);
  marquee = { layer, from: p, to: p };
  track(event, by => {
    if (marquee) marquee.to = { x: p.x + by.x, y: p.y + by.y };
    tell();
  }, cancelled => {
    const m = marquee;
    marquee = null;
    const places = stagePlaces(layer, shape, size);
    if (cancelled || !m || !places) return tell();
    if (Math.hypot(m.to.x - m.from.x, m.to.y - m.from.y) >= START) return pickVertices(layer, shape, combine(was, inRect(places, m.from, m.to), how));
    // Shift with a click on one that is picked lets go of it.
    if (under >= 0) return pickVertices(layer, shape, combine(was, [under], how === 'add' && was.includes(under) ? 'remove' : how));
    pickVertices(layer, shape, how === 'replace' ? [] : was);
  });
}
// A press on what is picked, or inside the frame round it, moves it; on a handle of the frame scales or turns it; anywhere
// else it picks. A vertex not picked is not moved straight away: where the mesh is fine, nearly every press is near one,
// and a rectangle could not be drawn.
function pressVertices(layer: string, shape: string, mark: string | undefined, p: Point, size: Size, event: PointerEvent) {
  const places = stagePlaces(layer, shape, size);
  if (!places) return;
  const list = pickedOf(layer, shape), span = spanOfPicked(places, list), plain = !event.shiftKey && !event.altKey && !event.ctrlKey;
  if (mark?.startsWith('handle ') && span) {
    const h = mark.slice(7) as Handle;
    if (h === 'turn') return dragVertices(layer, shape, 'turn', p, size, event);
    const x = h.includes('w') ? span.right : span.left, y = h.includes('n') ? span.bottom : span.top;
    return dragVertices(layer, shape, 'scale', p, size, event, { x, y });
  }
  const v = nearestVertex(places, p, REACH);
  if (plain && v >= 0 && list.includes(v)) return dragVertices(layer, shape, 'move', p, size, event);
  if (plain && span && list.length > 1 && p.x >= span.left - REACH && p.x <= span.right + REACH && p.y >= span.top - REACH && p.y <= span.bottom + REACH)
    return dragVertices(layer, shape, 'move', p, size, event);
  pressMarquee(layer, shape, v, p, size, event);
}

// With the arrow keys, a pixel of the layer's picture (Shift: ten); presses in quick succession are one step to undo.
const NUDGE_MS = 600;
let nudging: { layer: string; shape: string; gesture: number; timer: number } | null = null;
function nudgeVertices(layer: SceneLayer, shape: string, by: [number, number]) {
  const list = pickedOf(layer.id, shape), picture = scene()?.assets.find(a => a.id === layer.attributes.source);
  if (!list.length || !picture?.width || !picture.height) return;
  if (!nudging || nudging.layer !== layer.id || nudging.shape !== shape) nudging = { layer: layer.id, shape, gesture: newGesture(), timer: 0 };
  const n = nudging;
  clearTimeout(n.timer);
  n.timer = window.setTimeout(() => { if (nudging === n) nudging = null; }, NUDGE_MS);
  void bend(layer.id, [dragEdit(shape, list, { x: 0, y: 0 }, { move: [by[0] / picture.width, by[1] / picture.height], scale: [1, 1], turn: 0 })], n.gesture);
}
// The keys of the vertex tool, from the page's (keys.ts): the arrows move what is picked, Ctrl+A picks every vertex, Esc
// lets go of them. False when they are not its.
export function shapeKey(e: KeyboardEvent): boolean {
  const t = boneTool(), layer = boneLayer(), shape = t.shape;
  if (!t.on || t.mode !== 'shapes' || t.shaping !== 'vertices' || !layer || !shape) return false;
  const list = pickedOf(layer.id, shape), n = e.shiftKey ? 10 : 1;
  const by = ({ ArrowLeft: [-n, 0], ArrowRight: [n, 0], ArrowUp: [0, -n], ArrowDown: [0, n] } as Record<string, [number, number]>)[e.key];
  if (by && list.length && !e.ctrlKey && !e.altKey && !e.metaKey) nudgeVertices(layer, shape, by);
  else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'a') {
    const mesh = meshShown();
    if (!mesh || mesh.layer !== layer.id) return false;
    pickVertices(layer.id, shape, Array.from({ length: mesh.points.length / 2 }, (_, i) => i));
  } else if (e.key === 'Escape' && list.length) pickVertices(layer.id, shape, []);
  else return false;
  e.preventDefault();
  return true;
}

/* --- the axis a symmetric brush mirrors about --- */
// Also what a shape is mirrored about (ShapeView.tsx), shown while that is pointed at in its menu.
let peeked = false;
export const axisPeeked = () => peeked;
export function peekAxis(on: boolean) {
  peeked = on;
  tell();
}
function pressAxis(layer: string, p: Point, size: Size, event: PointerEvent) {
  const start = boneTool().axis;
  track(event, by => {
    const at = inBox(layer, { x: p.x + by.x, y: p.y + by.y }, size);
    if (at) setBoneTool({ axis: Math.min(1, Math.max(0, +at[0].toFixed(4))) });
  }, cancelled => { if (cancelled) setBoneTool({ axis: start }); });
}

/* --- a press on the stage --- */
// `mark`: what was pressed of the marks, as ShapeMarks.tsx names it: "axis", or "handle <nw|ne|se|sw|turn>".
export function pressShapes(layer: string | undefined, mark: string | undefined, p: Point, size: Size, event: PointerEvent) {
  const t = boneTool(), shape = t.shape;
  // The eyes are the layer's picture's, whatever shape is selected.
  if (layer && t.shaping === 'eyes') {
    const of = repairBrush().on ? sceneLayer(layer) : undefined;
    return of ? pressRepair(of, p, size, event) : pressEyes(layer, mark, p, size, event);
  }
  if (!layer || !shape || t.shaping === 'view' || event.button !== 0) return;
  if (mark === 'axis') return pressAxis(layer, p, size, event);
  if (t.shaping === 'vertices') return pressVertices(layer, shape, mark, p, size, event);
  pressSculpt(layer, shape, p, size, event);
}
