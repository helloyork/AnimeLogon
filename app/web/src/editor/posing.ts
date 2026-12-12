// The bone tool's pose mode: a bone turned about its head or moved, on the stage, with the keyboard or back to rest.
// What that sets is the bone's own rotation and place, by the rules key frames have everywhere (keying.ts): where the
// property has key frames, the one at the playhead, which automatic keying makes where there is none; without any, a
// first key frame at the playhead with automatic keying on, in the clip open if there is one, and the bone's fixed value
// with it off. What hangs from a bone goes with it. The mesh, its weights and the shapes are not touched.
//
// The stage plays on in this mode, as in the others that do not paint. Only while a bone is held does its clock stand
// still (toolhold.ts): what a drag sets belongs to one moment, and the picture would otherwise move on under the pointer.
import { t as tr } from '../i18n';
import { getState, select, toast } from '../store';
import type { BoneChain, ProjectScene, SceneBone, SceneLayer } from '../types';
import { boneTool, setBoneTool } from './bonetool';
import { allBones, boneKey, boneLabelIn, isUnder, parentOf, sameBone, type BoneAt } from './bonetree';
import { track } from './brush';
import { headHeld, openNow, playHead } from './clipview';
import { firstKey, keying, playheadIn, valueNow } from './keying';
import { valueName } from './scenewords';
import { liesOf, moving, turning, type Box, type Matrix } from './posemath';
import { boneLayer } from './rig';
import { bonePart, chainPart, chainsOf, edit, liveEdits, scene, sceneLayer, type Edit } from './scene';
import { boxOf, framesOf, jointsOf, tell, type Size } from './scenepointer';
import { within, type Point } from './scenesnap';
import { keyNear, keySet, trackOf, type Ease } from './tracks';

/* --- the bone that is posed --- */
export const POSE = ['rotation', 'x', 'y', 'scale-x', 'scale-y'] as const;
export type PoseProperty = (typeof POSE)[number];
const REST: Record<PoseProperty, number> = { rotation: 0, x: 0, y: 0, 'scale-x': 1, 'scale-y': 1 };
// As far as the scene format lets them (common/src/scenegraph.cpp).
const MOST: Record<PoseProperty, number> = { rotation: 36000, x: 10, y: 10, 'scale-x': 100, 'scale-y': 100 };

// The bone picked: of the chain that is selected, its first where none was.
export function posedBone(): { layer: SceneLayer; chains: BoneChain[]; bone: BoneAt } | null {
  const layer = boneLayer(), chains = chainsOf(layer), chain = chains.find(c => c.id === chainPart(getState().sel.part));
  return layer && chain ? { layer, chains, bone: { chain: chain.id, at: Math.min(boneTool().bone ?? 0, chain.joints.length - 2) } } : null;
}
export function pickBone(layer: string, b: BoneAt, pose = false) {
  if (getState().sel.inst !== layer || chainPart(getState().sel.part) !== b.chain) select(layer, bonePart(b.chain));
  setBoneTool({ bone: b.at, ...(pose ? { on: true, mode: 'pose', joint: null } : {}) });
}
const holderOf = (layer: SceneLayer, b: BoneAt) => `${layer.id}/${boneKey(b.chain, b.at)}`;

/* --- what a change sets --- */
// What sets a property of a bone at the playhead, and what it is there; or why it cannot be set: 'keys', it has key frames and
// none here, with automatic keying off; 'bound', a setting, the sound or data says what it is.
export type Setter = { now: number; keyed: boolean; set: (v: number) => Edit[] } | 'keys' | 'bound';
export function setterOf(s: ProjectScene, id: string, bone: SceneBone | undefined, property: PoseProperty, auto: boolean): Setter {
  const ref = { id, property }, t = trackOf(s, ref), raw = bone?.values[property];
  if (t) {
    const at = playheadIn(t, s);
    if (at === null) return 'bound';
    const there = keyNear(t.motion, at) >= 0;
    return auto || there ? { now: +valueNow(t, s), keyed: true, set: value => [keySet(ref, { at, value, ...(there ? {} : { ease: 'auto' as Ease }) })] } : 'keys';
  }
  if (raw?.startsWith('$') || bone?.motions.some(m => m.kind === 'drive' && m.property === property)) return 'bound';
  const now = raw === undefined ? REST[property] : +raw;
  if (auto) return { now, keyed: true, set: v => firstKey(ref, s, v) };
  return { now, keyed: false, set: v => [{ do: 'boneSet', id, values: { [property]: v === REST[property] ? null : v } }] };
}
const settersOf = (layer: SceneLayer, b: BoneAt, properties: readonly PoseProperty[]) => {
  const bone = layer.bones?.find(x => x.id === boneKey(b.chain, b.at));
  return properties.map(p => setterOf(scene()!, holderOf(layer, b), bone, p, keying().auto));
};
const can = (s: Setter): s is Exclude<Setter, string> => typeof s !== 'string';
// Said once in a while, as a drag asks again and again.
let toldAt = -Infinity;
function refuse(layer: SceneLayer, b: BoneAt, properties: readonly PoseProperty[], setters: Setter[]) {
  if (performance.now() - toldAt < 3000) return;
  toldAt = performance.now();
  const bound = setters.indexOf('bound');
  toast(bound < 0 ? tr('keys.not_here') : tr('bones.pose.bound', { name: boneLabelIn(chainsOf(layer), b), what: valueName('bone', properties[bound]) }));
}
const held = (p: PoseProperty, v: number) => Math.min(MOST[p], Math.max(p.startsWith('scale') ? 0 : -MOST[p], v));
const DIGITS: Record<PoseProperty, number> = { rotation: 1, x: 4, y: 4, 'scale-x': 3, 'scale-y': 3 };

/* --- a bone held --- */
// The bones as they were when it was taken hold of, for the marks to show where it came from.
export interface Ghost { head: number[]; tail: number[] }
interface Holding { layer: string; bone: BoneAt; ghosts: Ghost[] }
let holding: Holding | null = null;
export const poseHeld = () => holding;
const listeners = new Set<() => void>();
export const onPosing = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
// The playhead of a clip that follows an input does not go by the stage's clock: it stands still and goes on by itself.
let running = false;
function hold(h: Holding | null) {
  if (h && !holding && (running = !!openNow()?.input && !headHeld())) playHead(false);
  holding = h;
  listeners.forEach(f => f());
  if (!h && running) {
    running = false;
    playHead(true);
  }
  tell();
}

const fine = (v: number) => +v.toFixed(5);
const inBox = (layer: string, p: Point, size: Size): number[] | null => {
  const q = boxOf(layer, size, true), at = q && within(q, p);
  return at ? [fine(at.x), fine(at.y)] : null;
};
// The shape of the layer's box: its picture's.
function boxShape(layer: SceneLayer): Box {
  const a = scene()?.assets.find(x => x.id === layer.attributes.source);
  return a?.width && a?.height ? { width: a.width, height: a.height } : { width: 1, height: 1 };
}
const lieOf = (layer: string, b: BoneAt | null) => (b ? liesOf(framesOf(layer)?.[b.chain])[b.at] : undefined);
function ghostsOf(layer: SceneLayer, b: BoneAt): Ghost[] {
  const chains = chainsOf(layer);
  return allBones(chains).filter(x => isUnder(chains, x, b)).flatMap(x => {
    const head = lieOf(layer.id, x)?.head, j = jointsOf(layer.id)?.[x.chain];
    return head && j ? [{ head: [...head], tail: [j[x.at * 2 + 2], j[x.at * 2 + 3]] }] : [];
  });
}

export type Way = 'turn' | 'move';
const PROPERTIES: Record<Way, readonly PoseProperty[]> = { turn: ['rotation'], move: ['x', 'y'] };
const SNAP = 15;

// Takes hold of a bone: null, and said why, where it cannot be changed. `to` is told each place the pointer comes to.
interface Grip { to(p: Point, kept: boolean): void; by(d: Point, size: Size): void; end(): void; cancel(): void }
function take(layer: SceneLayer, b: BoneAt, way: Way, p: Point | null, size: Size): Grip | null {
  // Held from here on, so that what it is now and what is set are of one moment.
  hold({ layer: layer.id, bone: b, ghosts: ghostsOf(layer, b) });
  const properties = PROPERTIES[way], setters = settersOf(layer, b, properties), lie = lieOf(layer.id, b), from = p && inBox(layer.id, p, size);
  if (!setters.every(can) || !lie || (p && !from)) {
    hold(null);
    if (!setters.every(can)) refuse(layer, b, properties, setters);
    return null;
  }
  const parent: Matrix | null = lieOf(layer.id, parentOf(chainsOf(layer), b))?.m ?? null, box = boxShape(layer);
  const live = liveEdits(undefined, tr('step.pose', { name: boneLabelIn(chainsOf(layer), b) }));
  const round = from && way === 'turn' ? turning(lie.head, parent, box, from) : null;
  const sum = [0, 0];
  const put = (values: number[]) => live.step(setters.filter(can).flatMap((s, i) => s.set(+held(properties[i], values[i]).toFixed(DIGITS[properties[i]]))));
  const start = setters.filter(can).map(s => s.now);
  return {
    to(q, kept) {
      if (round) {
        const at = inBox(layer.id, q, size);
        if (!at) return;
        const v = start[0] + round(at);
        return put([kept ? Math.round(v / SNAP) * SNAP : v]);
      }
      const dx = q.x - p!.x, dy = q.y - p!.y, along = Math.abs(dx) >= Math.abs(dy);
      const at = inBox(layer.id, kept ? { x: p!.x + (along ? dx : 0), y: p!.y + (along ? 0 : dy) } : q, size);
      if (!at) return;
      const [x, y] = moving(parent, box, from!, at);
      put([start[0] + x, start[1] + y]);
    },
    // From where it is, `d` degrees on or so many pixels of the stage.
    by(d, at) {
      if (way === 'turn') sum[0] += d.x || d.y;
      else {
        const a = inBox(layer.id, { x: 0, y: 0 }, at), z = inBox(layer.id, d, at);
        if (!a || !z) return;
        const [x, y] = moving(parent, box, a, z);
        sum[0] += x;
        sum[1] += y;
      }
      put(start.map((v, i) => v + sum[i]));
    },
    end() {
      hold(null);
      void live.end();
    },
    cancel() {
      hold(null);
      live.cancel();
    },
  };
}

/* --- on the stage --- */
const START = 3;
export function pressPose(layer: string, b: BoneAt, way: Way, p: Point, size: Size, event: PointerEvent) {
  endPose();
  pickBone(layer, b);
  let grip: Grip | null = null, refused = false;
  track(event, (by, e) => {
    if (refused) return;
    if (!grip) {
      if (Math.hypot(by.x, by.y) < START) return;
      const l = sceneLayer(layer);
      grip = l ? take(l, b, way, p, size) : null;
      if (!grip) return void (refused = true);
    }
    grip.to({ x: p.x + by.x, y: p.y + by.y }, e.shiftKey);
  }, cancelled => (cancelled ? grip?.cancel() : grip?.end()));
}

/* --- with the keyboard --- */
// Steps in quick succession are one step to undo.
const NUDGE_MS = 600;
let nudging: { layer: string; bone: BoneAt; way: Way; grip: Grip } | null = null, timer = 0;
export function nudgePose(d: Point, size: Size) {
  const now = posedBone(), way = boneTool().way;
  if (!now) return;
  if (nudging && (nudging.layer !== now.layer.id || !sameBone(nudging.bone, now.bone) || nudging.way !== way)) endPose();
  if (!nudging) {
    const grip = take(now.layer, now.bone, way, null, size);
    if (!grip) return;
    nudging = { layer: now.layer.id, bone: now.bone, way, grip };
  }
  nudging.grip.by(d, size);
  clearTimeout(timer);
  timer = window.setTimeout(endPose, NUDGE_MS);
}
export function endPose() {
  clearTimeout(timer);
  const n = nudging;
  nudging = null;
  n?.grip.end();
}

/* --- back to rest --- */
// Of one bone or all: each property by the same rules, so a key frame at the playhead where it has them, and nothing
// where it rests there already. No key frame is taken away.
export function restEdits(s: ProjectScene, layer: SceneLayer, bones: BoneAt[], auto: boolean): { edits: Edit[]; missed: boolean } {
  const edits: Edit[] = [];
  let missed = false;
  for (const b of bones) {
    const id = holderOf(layer, b), bone = layer.bones?.find(x => x.id === boneKey(b.chain, b.at));
    for (const p of bone ? POSE : []) {
      const t = trackOf(s, { id, property: p });
      if (t && Math.abs(+valueNow(t, s) - REST[p]) < 1e-6) continue;
      if (!t && bone!.values[p] === undefined) continue;
      // A fixed value is let go of, with automatic keying on too: there is nothing to come back from later.
      const set = setterOf(s, id, bone, p, auto && !!t);
      if (can(set)) edits.push(...set.set(REST[p]));
      else missed ||= set === 'keys';
    }
  }
  return { edits, missed };
}
export async function resetPose(all: boolean) {
  endPose();
  const layer = boneLayer(), now = posedBone(), s = scene();
  if (!layer || !s || (!all && !now)) return;
  const { edits, missed } = restEdits(s, layer, all ? allBones(chainsOf(layer)) : [now!.bone], keying().auto);
  if (edits.length) await edit(edits, { step: all ? tr('step.pose_reset_all') : tr('step.pose_reset', { name: boneLabelIn(now!.chains, now!.bone) }) });
  else if (missed) toast(tr('keys.not_here'));
}

/* --- K --- */
// Key frames at the playhead for the bone picked, as it is there: on what it has key frames for, or its rotation where
// it has none at all.
export function keyPose(): boolean {
  const now = posedBone(), s = scene();
  if (!now || !s) return false;
  const id = holderOf(now.layer, now.bone), keyed = POSE.filter(p => trackOf(s, { id, property: p })), bone = now.layer.bones?.find(b => b.id === boneKey(now.bone.chain, now.bone.at));
  const setters = (keyed.length ? keyed : ['rotation' as const]).map(p => setterOf(s, id, bone, p, true)), open = setters.filter(can);
  if (open.length) void edit(open.flatMap(x => x.set(x.now)));
  else refuse(now.layer, now.bone, ['rotation'], setters);
  return true;
}
