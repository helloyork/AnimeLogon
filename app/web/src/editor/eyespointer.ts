// The eyes of the layer the bone tool works on (types.ts SceneEye), framed in its shapes' Eyes tool: a box drawn round
// an eye, or round both, in which the native side finds them and their three lines (app/src/eyefinder.h); then the
// points of the lines dragged onto the picture's own, and with eyes that look about (eyeslids.ts) those of the irises. Each is one step. Until a drag is let go it is only here, and the
// marks (EyeMarks.tsx) are drawn from here.
import { useSyncExternalStore } from 'react';
import { newGesture } from '../preview';
import { toast } from '../store';
import type { SceneEye, SceneLayer } from '../types';
import { boneTool } from './bonetool';
import { track } from './brush';
import { findIrises, lidsOf, lookStraight, repairBrush, setRepairBrush, styleOf } from './eyeslids';
import { askEyes, edit, scene } from './scene';
import { inBox, tell, type Size } from './scenepointer';
import type { Point } from './scenesnap';

export type EyeLine = 'upper' | 'lash' | 'lower';
export const EYE_LINES: EyeLine[] = ['upper', 'lash', 'lower'];
type Box = [number, number, number, number];

/* --- what is shown --- */
// The eyes as a drag has them so far; the box being drawn; the eye picked, whose points the keyboard moves and which
// Delete takes away; and a box being looked in.
let held: { layer: string; eyes: SceneEye[] } | null = null;
let marquee: { layer: string; from: Point; to: Point } | null = null;
let picked: { layer: string; eye: number } | null = null;
let looking = false;
const listeners = new Set<() => void>();
function changed() {
  listeners.forEach(f => f());
  tell();
}
let version = 0;
const bump = () => { version++; changed(); };
export const useEyes = () => useSyncExternalStore(f => { listeners.add(f); return () => { listeners.delete(f); }; }, () => version);

export const eyesOf = (layer: string): SceneEye[] => (held?.layer === layer ? held.eyes : scene()?.eyes?.[layer] ?? []);
export const eyeMarquee = (layer: string) => (marquee?.layer === layer ? marquee : null);
export const pickedEye = (layer: string) => (picked?.layer === layer && picked.eye < eyesOf(layer).length ? picked.eye : null);
export const lookingForEyes = () => looking;
export function pickEye(layer: string, eye: number | null) {
  picked = eye === null ? null : { layer, eye };
  bump();
}

// Each eye's name: where it is on the picture.
export const eyeSide = (eyes: SceneEye[], i: number) => (eyes.length > 1 ? (i ? 'right' : 'left') : (eyes[i].corners[0][0] + eyes[i].corners[1][0]) / 2 < 0.5 ? 'left' : 'right');

/* --- the lines --- */
// A line's places from corner to corner, its own points between them.
export const lineOf = (eye: SceneEye, line: EyeLine): [number, number][] => [eye.corners[0], ...eye[line], eye.corners[1]];
// A smooth curve through them (Catmull-Rom, as app/src/eyefinder.cpp Curve draws it), `per` places between each two.
export function curveThrough(points: Point[], per = 12): Point[] {
  const out: Point[] = [], n = points.length;
  if (n < 2) return points.slice();
  for (let i = 0; i < n - 1; i++) {
    const p0 = points[Math.max(i - 1, 0)], p1 = points[i], p2 = points[i + 1], p3 = points[Math.min(i + 2, n - 1)];
    for (let k = 0; k < per; k++) {
      const t = k / per, c = (a: number, b: number, cc: number, d: number) => 0.5 * (2 * b + (cc - a) * t + (2 * a - 5 * b + 4 * cc - d) * t * t + (3 * b - a - 3 * cc + d) * t * t * t);
      out.push({ x: c(p0.x, p1.x, p2.x, p3.x), y: c(p0.y, p1.y, p2.y, p3.y) });
    }
  }
  out.push(points[n - 1]);
  return out;
}

// Whether a layer's irises are shown, to be put right: those of eyes that look about.
export const irisesOf = (layer: string) => styleOf(layer).gaze && !lidsOf(layer)?.whole;
// The outline of an iris, `n` places round it.
export function irisRound(iris: [number, number][], n = 48): [number, number][] {
  const [m, s, u] = iris;
  return Array.from({ length: n }, (_, i) => {
    const t = (i / n) * 2 * Math.PI, c = Math.cos(t), d = Math.sin(t);
    return [m[0] + (s[0] - m[0]) * c + (u[0] - m[0]) * d, m[1] + (s[1] - m[1]) * c + (u[1] - m[1]) * d] as [number, number];
  });
}

// A mark's place in the eyes: "eye <n> corner <0|1>", "eye <n> <line> <i>" or "eye <n> iris <i>": an iris's middle, the
// right and the lower end of its axes, and the ends across from those.
export interface EyeMark { eye: number; line: EyeLine | 'corner' | 'iris'; at: number }
export const IRIS_MARKS = 5;
export function markOf(mark: string | undefined): EyeMark | null {
  const m = /^eye (\d+) (corner|upper|lash|lower|iris) (\d+)$/.exec(mark ?? '');
  return m ? { eye: +m[1], line: m[2] as EyeMark['line'], at: +m[3] } : null;
}
export const markName = (m: EyeMark) => `eye ${m.eye} ${m.line} ${m.at}`;
const across = (middle: [number, number], p: [number, number]): [number, number] => [2 * middle[0] - p[0], 2 * middle[1] - p[1]];
export function placeOf(eye: SceneEye, m: EyeMark): [number, number] {
  if (m.line !== 'iris') return m.line === 'corner' ? eye.corners[m.at] : eye[m.line][m.at];
  const iris = eye.iris!;
  return m.at > 2 ? across(iris[0], iris[m.at - 2]) : iris[m.at];
}
const fine = (v: number) => +Math.min(1, Math.max(0, v)).toFixed(5);
export function movedEyes(eyes: SceneEye[], m: EyeMark, to: [number, number]): SceneEye[] {
  return eyes.map((eye, i) => {
    if (i !== m.eye) return eye;
    if (m.line === 'iris') {
      if (!eye.iris) return eye;
      // By its middle all of it goes; by an end that axis turns and grows, the middle staying.
      const iris = eye.iris, by = [to[0] - iris[0][0], to[1] - iris[0][1]], end = m.at > 2 ? across(iris[0], to) : to;
      return { ...eye, iris: iris.map((p, j) => (m.at === 0 ? [p[0] + by[0], p[1] + by[1]] : j === (m.at > 2 ? m.at - 2 : m.at) ? end : p).map(fine) as [number, number]) };
    }
    const put = (list: [number, number][]) => list.map((p, j) => (j === m.at ? [fine(to[0]), fine(to[1])] as [number, number] : p));
    return m.line === 'corner' ? { ...eye, corners: put(eye.corners) } : { ...eye, [m.line]: put(eye[m.line]) };
  });
}

/* --- steps --- */
async function put(layer: string, eyes: SceneEye[], gesture = newGesture()) {
  held = { layer, eyes };
  bump();
  await edit([{ do: 'eyesSet', id: layer, eyes }], { gesture });
  if (held?.eyes === eyes) held = null;
  bump();
}
export async function removeEye(layer: string, eye: number) {
  const eyes = eyesOf(layer);
  if (eye >= eyes.length) return;
  picked = null;
  await put(layer, eyes.filter((_, i) => i !== eye));
}

// When nothing like an eye is found in the box: one as wide as most of it, for its points to be dragged onto the eye.
function plainEye(b: Box): SceneEye {
  const [l, t, r, bottom] = b, w = r - l, h = bottom - t, x = (f: number) => l + w * f, y = (f: number) => t + h * f;
  const across = [0.3, 0.5, 0.7];
  return {
    box: b, corners: [[x(0.12), y(0.55)], [x(0.88), y(0.55)]],
    upper: across.map((f, i) => [x(f), y(i === 1 ? 0.22 : 0.28)]), lash: across.map((f, i) => [x(f), y(i === 1 ? 0.34 : 0.4)]),
    lower: across.map((f, i) => [x(f), y(i === 1 ? 0.8 : 0.74)]),
  } as SceneEye;
}
// What was found takes the place of the eyes it is over; a pair at most stays, the nearest to it.
function together(was: SceneEye[], found: SceneEye[], b: Box): SceneEye[] {
  const over = (e: SceneEye) => Math.max(e.corners[0][0], b[0]) < Math.min(e.corners[1][0], b[2]);
  const middle = (b[0] + b[2]) / 2, far = (e: SceneEye) => Math.abs((e.corners[0][0] + e.corners[1][0]) / 2 - middle);
  const kept = was.filter(e => !over(e)).sort((p, q) => far(p) - far(q)).slice(0, Math.max(0, 2 - found.length));
  return [...kept, ...found.slice(0, 2)].sort((p, q) => p.corners[0][0] - q.corners[0][0]);
}
async function lookIn(layer: string, b: Box) {
  looking = true;
  bump();
  const a = await askEyes(layer, b);
  looking = false;
  if (a.why) {
    bump();
    return toast(a.why);
  }
  const found = a.eyes?.length ? a.eyes : [plainEye(b)];
  const eyes = together(eyesOf(layer), found, b);
  picked = { layer, eye: eyes.indexOf(found[0]) };
  const gesture = newGesture();
  await put(layer, eyes, gesture);
  if (a.eyes?.length && irisesOf(layer)) await findIrises(layer, gesture);
}
// The box an eye was framed by, looked in again: its lines as they are found there.
export async function findAgain(layer: string, eye: number) {
  const e = eyesOf(layer)[eye];
  if (e) await lookIn(layer, e.box);
}

/* --- the pointer --- */
const START = 3;  // how far the pointer goes, in pixels of the stage, before a press is a drag
function dragPoint(layer: string, m: EyeMark, p: Point, size: Size, event: PointerEvent) {
  const from = inBox(layer, p, size), eyes = eyesOf(layer), eye = eyes[m.eye];
  if (!from || !eye) return;
  pickEye(layer, m.eye);
  const was = placeOf(eye, m);
  let going = false, now = eyes;
  lookStraight(m.line === 'iris');
  track(event, by => {
    const at = inBox(layer, { x: p.x + by.x, y: p.y + by.y }, size);
    if (!at || (!going && Math.hypot(by.x, by.y) < START)) return;
    going = true;
    now = movedEyes(eyes, m, [was[0] + at[0] - from[0], was[1] + at[1] - from[1]]);
    held = { layer, eyes: now };
    changed();
  }, cancelled => {
    lookStraight(false);
    if (cancelled || !going) {
      held = null;
      return bump();
    }
    void put(layer, now);
  });
}
function drawBox(layer: string, p: Point, size: Size, event: PointerEvent) {
  marquee = { layer, from: p, to: p };
  pickEye(layer, null);
  track(event, by => {
    if (marquee) marquee.to = { x: p.x + by.x, y: p.y + by.y };
    changed();
  }, cancelled => {
    const m = marquee;
    marquee = null;
    changed();
    if (cancelled || !m || Math.hypot(m.to.x - m.from.x, m.to.y - m.from.y) < START * 2) return;
    const a = inBox(layer, m.from, size), b = inBox(layer, m.to, size);
    if (!a || !b) return;
    const box: Box = [fine(Math.min(a[0], b[0])), fine(Math.min(a[1], b[1])), fine(Math.max(a[0], b[0])), fine(Math.max(a[1], b[1]))];
    if (box[2] - box[0] < 0.002 || box[3] - box[1] < 0.002) return;
    void lookIn(layer, box);
  });
}
// A press on the stage: on a point of a line it moves it, anywhere else it draws a box to find eyes in. `mark` is the
// point's, as EyeMarks.tsx names it.
export function pressEyes(layer: string, mark: string | undefined, p: Point, size: Size, event: PointerEvent) {
  if (event.button !== 0 || looking) return;
  const m = markOf(mark);
  if (m) return dragPoint(layer, m, p, size, event);
  drawBox(layer, p, size, event);
}

/* --- the keyboard --- */
// The arrows move a point a pixel of the picture (Shift: ten); presses in quick succession are one step to undo.
const NUDGE_MS = 600;
let nudging: { layer: string; mark: string; gesture: number; timer: number; eyes: SceneEye[] } | null = null;
export function nudgeEyePoint(layer: SceneLayer, m: EyeMark, by: [number, number]) {
  const picture = scene()?.assets.find(a => a.id === layer.attributes.source), eye = eyesOf(layer.id)[m.eye];
  if (!picture?.width || !picture.height || !eye) return;
  const name = markName(m);
  if (!nudging || nudging.layer !== layer.id || nudging.mark !== name) nudging = { layer: layer.id, mark: name, gesture: newGesture(), timer: 0, eyes: eyesOf(layer.id) };
  const n = nudging, at = placeOf(n.eyes[m.eye], m);
  clearTimeout(n.timer);
  lookStraight(m.line === 'iris');
  n.timer = window.setTimeout(() => {
    if (nudging !== n) return;
    nudging = null;
    lookStraight(false);
  }, NUDGE_MS);
  n.eyes = movedEyes(n.eyes, m, [at[0] + by[0] / picture.width, at[1] + by[1] / picture.height]);
  void put(layer.id, n.eyes, n.gesture);
}
// Delete takes away the eye picked, Esc lets go of it. False when they are not the tool's.
export function eyeKey(e: KeyboardEvent, layer: SceneLayer | undefined): boolean {
  const t = boneTool();
  if (!t.on || t.mode !== 'shapes' || t.shaping !== 'eyes' || !layer) return false;
  if (e.key === 'Escape' && repairBrush().on) {
    setRepairBrush({ on: false });
    e.preventDefault();
    return true;
  }
  const eye = pickedEye(layer.id);
  if (eye === null) return false;
  if (e.key === 'Delete' || e.key === 'Backspace') void removeEye(layer.id, eye);
  else if (e.key === 'Escape') pickEye(layer.id, null);
  else return false;
  e.preventDefault();
  return true;
}
