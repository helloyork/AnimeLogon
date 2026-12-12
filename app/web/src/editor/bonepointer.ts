// The pointer with the bone tool: a line drawn down a lock of hair, by hand or point by point, and joints that are
// moved. Nothing of it is in the page's state until it is let go: the marks (BoneMarks.tsx) are drawn from here.
// While a line is drawn or a joint is held the layer is at rest, which is how its bones are said, and the last
// place stays marked until the weights are made.
import { send } from '../native';
import { getState, select } from '../store';
import type { BoneChain } from '../types';
import { boneTool, setBoneTool } from './bonetool';
import { countOf, endsAt } from './bonetree';
import { track } from './brush';
import { liesOf } from './posemath';
import { pickBone, posedBone, pressPose } from './posing';
import { onLids, shutAt } from './eyeslids';
import { bend, boneLayer, holds, nextSway } from './rig';
import { askHit, bonePart, chainPart, chainsOf, findLayer, sceneLayer } from './scene';
import { boxOf, framesOf, jointsOf, tell, type Size } from './scenepointer';
import { askStage } from './stageclock';
import { pointAt, within, type Point } from './scenesnap';

// The line being drawn: its points so far and where the next would be; `from`, the joint it was begun at.
export interface Drawn { layer: string; points: number[][]; next: number[] | null; from?: { chain: string; at: number }; byHand: boolean; sent: boolean }
// The joint being moved, and where to.
export interface Moved { layer: string; chain: string; at: number; to: number[]; sent: boolean }
let line: Drawn | null = null, joint: Moved | null = null;
export const drawn = () => line;
export const moved = () => joint;

/* --- what the stage is told --- */
// Pointed at, the bones stand still to be taken, and go on a little after.
const ON_MS = 350;
let on = '', said = '', pointed = false, later = 0, shownShut: number | null = null;
function say() {
  // Weights, and the mesh, are shown where the picture is at rest; a shape that is edited alone at its whole weight; the
  // eyes on the picture at rest, as their lines are of it. Bones are posed as they are at the playhead.
  const t = boneTool(), eyes = !!on && t.mode === 'shapes' && t.shaping === 'eyes', shape = on && t.mode === 'shapes' && t.shaping !== 'view' && !eyes && t.shape ? t.shape : '';
  const shown = eyes ? shutAt() : null;
  const m = { layer: on, rest: t.mode !== 'pose' && (!!line || !!joint || pointed || !!shape || eyes || (!!on && (t.mode === 'weights' || t.mode === 'mesh' || t.mesh))), shape, ...(shown !== null ? { lids: shown } : {}) }, text = JSON.stringify(m);
  if (text !== said) send('projectBones', m);
  // Held at one moment, the stage does not ask for another frame by itself.
  if (shown !== shownShut) askStage();
  shownShut = shown;
  said = text;
  tell();
}
onLids(say);
export function bonesOn(layer: string) {
  on = layer;
  if (!layer) {
    line = joint = null;
    pointed = false;
  }
  say();
}
export function pointAtBones(now: boolean) {
  clearTimeout(later);
  if (now) {
    pointed = true;
    say();
  } else later = window.setTimeout(() => { pointed = false; say(); }, ON_MS);
}

/* --- places --- */
// In the layer's box, as it is in the frame shown.
const fine = (v: number) => +v.toFixed(5);
export function inBox(layer: string, p: Point, size: Size): number[] | null {
  const q = boxOf(layer, size, true), at = q && within(q, p);
  return at ? [fine(at.x), fine(at.y)] : null;
}
// Where a chain's joints are marked: as the frame shown bends them, and the one that is held where it is held.
export function shownJoints(layer: string, c: BoneChain): number[][] {
  const now = jointsOf(layer)?.[c.id], out = now?.length === c.joints.length * 2 ? c.joints.map((_, i) => [now[i * 2], now[i * 2 + 1]]) : c.joints.map(j => j);
  if (joint?.layer === layer && joint.chain === c.id && joint.at < out.length) out[joint.at] = joint.to;
  return out;
}
// Where its bones begin: at their joints, or in a pose that moves one, where that is.
export function shownHeads(layer: string, c: BoneChain, joints: number[][]): number[][] {
  const lies = joint?.layer === layer && joint.chain === c.id ? [] : liesOf(framesOf(layer)?.[c.id]);
  return lies.length === countOf(c) ? lies.map(l => l.head) : joints.slice(0, -1);
}
const onStage = (layer: string, at: number[], size: Size): Point | null => {
  const q = boxOf(layer, size, true);
  return q && pointAt(q, at[0], at[1]);
};

/* --- drawing --- */
// How near a joint a line begins at it, how far the pointer goes before it draws, and how far apart the points of
// a line drawn by hand are, in pixels.
const REACH = 12, START = 4, STEP = 3;
function jointNear(layer: string, p: Point, size: Size): { chain: string; at: number; place: number[] } | null {
  let best: ReturnType<typeof jointNear> = null, least = REACH;
  // A bone placed by itself may hang from the figure's own.
  for (const c of chainsOf(sceneLayer(layer))) {
    if (holds(c) && !boneTool().single) continue;
    shownJoints(layer, c).forEach((j, at) => {
      const q = onStage(layer, j, size), off = q ? Math.hypot(q.x - p.x, q.y - p.y) : Infinity;
      if (off < least) [best, least] = [{ chain: c.id, at, place: c.joints[at] }, off];
    });
  }
  return best;
}
function begin(layer: string, p: Point, size: Size): Drawn | null {
  const near = jointNear(layer, p, size), first = near?.place ?? inBox(layer, p, size);
  return first && { layer, points: [first], next: null, byHand: false, sent: false, ...(near ? { from: { chain: near.chain, at: near.at } } : {}) };
}
// What was drawn becomes a chain, which is selected: its sway is beside the stage.
export async function endLine() {
  const l = line, t = boneTool(), layer = l && sceneLayer(l.layer);
  if (!l || l.sent) return;
  if (!layer || l.points.length < 2) return cancelLine();
  l.sent = true;
  l.next = null;
  say();
  // One placed by itself hangs from the bone that is picked, unless it begins at a joint.
  const on = t.single && !l.from ? posedBone()?.bone : undefined;
  const a = await bend(l.layer, [t.single
    ? { do: 'draw', single: true, points: [l.points[0], l.points.at(-1)], stiff: t.stiff, ...(l.from ? { from: l.from } : on ? { on: on.chain, bone: on.at } : {}) }
    : { do: 'draw', points: l.points, parts: t.parts, stiff: t.stiff, ...(l.from ? { from: l.from } : {}), ...(t.stiff ? {} : { sway: nextSway(layer) }) }]);
  if (line === l) line = null;
  if (a.ok && a.made[0] && boneTool().on) select(l.layer, bonePart(a.made[0]));
  say();
}
export function cancelLine(): boolean {
  if (!line || line.sent) return false;
  line = null;
  say();
  return true;
}
// The last point of a line that is set point by point, taken back.
export function dropPoint(): boolean {
  if (!line || line.sent) return false;
  line.points.pop();
  if (!line.points.length) return cancelLine();
  say();
  return true;
}
// A point more where the pointer or the keyboard's mark is; a second time at one place ends the line.
export function setPoint(p: Point, size: Size, ends = false) {
  const layer = boneLayer();
  if (!layer || line?.sent) return;
  if (!line) line = begin(layer.id, p, size);
  else {
    const at = inBox(line.layer, p, size), last = onStage(line.layer, line.points.at(-1)!, size);
    if (ends || (last && Math.hypot(last.x - p.x, last.y - p.y) < START)) return void endLine();
    if (at) line.points.push(at);
    if (at && boneTool().single) return void endLine();
  }
  say();
}
export function pointLine(p: Point, size: Size) {
  if (!line || line.sent || line.byHand) return;
  line.next = inBox(line.layer, p, size);
  tell();
}

function pressLine(p: Point, size: Size, event: PointerEvent, count: number) {
  const layer = boneLayer();
  if (!layer || line?.sent) return;
  if (line) return setPoint(p, size, count > 1);
  const l = line = begin(layer.id, p, size);
  if (!l) return;
  say();
  let last = p;
  track(event, by => {
    const to = { x: p.x + by.x, y: p.y + by.y };
    if (Math.hypot(to.x - last.x, to.y - last.y) < (l.byHand ? STEP : START)) return;
    l.byHand = true;
    last = to;
    const at = inBox(l.layer, to, size);
    if (at && line === l) l.points = boneTool().single ? [l.points[0], at] : [...l.points, at];
  }, cancelled => {
    if (cancelled) cancelLine();
    else if (l.byHand && line === l) void endLine();
  });
}

/* --- joints --- */
async function putJoint(m: Moved) {
  m.sent = true;
  say();
  await bend(m.layer, [{ do: 'joint', chain: m.chain, at: m.at, to: m.to }]);
  if (joint === m) joint = null;
  say();
}
function pressJoint(layer: string, chain: string, at: number, size: Size, event: PointerEvent) {
  if (chainPart(getState().sel.part) !== chain || getState().sel.inst !== layer) select(layer, bonePart(chain));
  setBoneTool({ joint: at, bone: Math.max(0, at - 1) });
  const c = chainsOf(sceneLayer(layer)).find(x => x.id === chain), here = c && onStage(layer, shownJoints(layer, c)[at], size);
  if (!here) return;
  let m: Moved | null = null;
  track(event, by => {
    if (!m && Math.hypot(by.x, by.y) < START - 1) return;
    const to = inBox(layer, { x: here.x + by.x, y: here.y + by.y }, size);
    if (!to) return;
    if (!m) {
      joint = m = { layer, chain, at, to, sent: false };
      say();
    }
    m.to = to;
  }, cancelled => {
    if (!m) return;
    if (!cancelled) return void putJoint(m);
    if (joint === m) joint = null;
    say();
  });
}
// With the arrow keys; steps in quick succession are one step to undo.
const NUDGE_MS = 600;
let timer = 0;
export function nudgeJoint(layer: string, c: BoneChain, at: number, by: Point, size: Size) {
  if (joint && (joint.sent || joint.chain !== c.id || joint.at !== at)) endJoint();
  joint ??= { layer, chain: c.id, at, to: c.joints[at], sent: false };
  const here = onStage(layer, joint.to, size), to = here && inBox(layer, { x: here.x + by.x, y: here.y + by.y }, size);
  if (to) joint.to = to;
  say();
  clearTimeout(timer);
  timer = window.setTimeout(endJoint, NUDGE_MS);
}
export function endJoint() {
  clearTimeout(timer);
  if (timer && joint && !joint.sent) void putJoint(joint);
  timer = 0;
}
export const splitBone = (layer: string, chain: string, at: number, to?: number[]) => bend(layer, [{ do: 'split', chain, at, ...(to ? { to } : {}) }]);
export const joinBones = (layer: string, chain: string, at: number) => bend(layer, [{ do: 'join', chain, at }]);

/* --- a press on the stage --- */
// `mark`: what was pressed of the marks, as BoneMarks.tsx names it: "joint <chain> <at>", "bone <chain> <at>", or in
// the pose mode "ring <chain> <at>", round the head of the bone that is picked.
export function pressBones(mark: string | undefined, p: Point, size: Size, event: PointerEvent, count: number) {
  if (boneTool().mode === 'add') return pressLine(p, size, event, count);
  const layer = boneLayer(), [what, chain, number] = mark?.split(' ') ?? [], at = +number;
  if (boneTool().mode === 'pose' && layer && what) {
    // The end of a bone turns or moves it, as the bone itself does. Where a chain begins at the end of the bone it hangs
    // from, the two marks are one place, and turning there turns that bone; elsewhere there is nothing to turn at a
    // bone's head, which picks it.
    const b = { chain, at: what === 'joint' ? Math.max(0, at - 1) : at };
    if (what === 'ring') return pressPose(layer.id, b, 'turn', p, size, event);
    if (what !== 'joint' || at || boneTool().way === 'move') return pressPose(layer.id, b, boneTool().way, p, size, event);
    const end = endsAt(chainsOf(layer), chain);
    return end ? pressPose(layer.id, end, 'turn', p, size, event) : pickBone(layer.id, b);
  }
  if (layer && what === 'joint') return pressJoint(layer.id, chain, at, size, event);
  if (layer && what === 'bone') {
    // A second press on a bone puts a joint there.
    if (count === 2) void splitBone(layer.id, chain, at, inBox(layer.id, p, size) ?? undefined);
    else pickBone(layer.id, { chain, at });
    return;
  }
  void pick(p, size);
}
// Elsewhere it picks the picture that is there, or lets go of the chain.
async function pick(p: Point, size: Size) {
  const ids = await askHit(p.x / size.width, p.y / size.height), id = ids.find(x => findLayer(x)?.layer.kind === 'layer'), now = boneLayer()?.id;
  if (!boneTool().on) return;
  if (id && id !== now) select(id);
  else if (now && chainPart(getState().sel.part)) select(now);
  setBoneTool({ joint: null });
}
