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
import { firstKey, keying, newEase, playheadIn, sayRefused, targetOf, totalNow, valueNow, weightNow } from './keying';
import { valueName } from './scenewords';
import { liesOf, moving, turning, type Box, type Matrix } from './posemath';
import { boneLayer } from './rig';
import { bonePart, chainPart, chainsOf, edit, liveEdits, scene, sceneLayer, type Edit } from './scene';
import { boxOf, framesOf, jointsOf, tell, type Size } from './scenepointer';
import { within, type Point } from './scenesnap';
import { keyNear, keySet, trackOf, type TrackRef } from './tracks';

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
export const holderOf = (layer: SceneLayer, b: BoneAt) => `${layer.id}/${boneKey(b.chain, b.at)}`;

/* --- what a change sets --- */
// What sets a property of a bone at the playhead, and what it is there; or why it cannot be set: 'keys', it has key frames and
// none here, with automatic keying off; 'bound', a setting, the sound or data says what it is; 'muted' or 'weight', the
// additive track that takes it is not heard.
// `now` is what the track that takes it has there itself, so that what the others add is left to them and counted once;
// `total` what they come to together, as the bone stands but for waves and sway; and `per` how much of its own value the
// track changes by for the bone to change by one, as it is added at a weight. `added`: the track is an additive one.
export type Setter = { now: number; total: number; per: number; keyed: boolean; added?: TrackRef; set: (v: number) => Edit[] } | 'keys' | 'bound' | 'muted' | 'weight';
export function setterOf(s: ProjectScene, id: string, bone: SceneBone | undefined, property: PoseProperty, auto: boolean): Setter {
  const into = targetOf({ id, property }, s), ref: TrackRef = into?.ref ?? { id, property }, t = into ?? trackOf(s, ref), raw = bone?.values[property];
  const weight = into ? weightNow(into, s) : 1;
  if (typeof weight !== 'number') return weight;
  const total = (now: number) => totalNow({ id, property }, s, raw ?? String(REST[property]), undefined, true) ?? now, per = 1 / weight, added = into ? { added: ref } : {};
  if (t) {
    const at = playheadIn(t, s);
    if (at === null) return 'bound';
    const there = keyNear(t.motion, at) >= 0;
    return auto || there ? { now: +valueNow(t, s), total: total(+valueNow(t, s)), per, keyed: true, ...added, set: value => [keySet(ref, { at, value, ...(there ? {} : newEase(t, s, at)) })] } : 'keys';
  }
  if (raw?.startsWith('$') || bone?.motions.some(m => m.kind === 'drive' && m.property === property)) return 'bound';
  const now = raw === undefined ? REST[property] : +raw;
  if (auto) return { now, total: total(now), per, keyed: true, set: v => firstKey(ref, s, v) };
  return { now, total: total(now), per, keyed: false, set: v => [{ do: 'boneSet', id, values: { [property]: v === REST[property] ? null : v } }] };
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
  const bound = setters.indexOf('bound'), silent = setters.findIndex(x => x === 'muted' || x === 'weight');
  if (silent >= 0) return sayRefused(targetOf({ id: holderOf(layer, b), property: properties[silent] }, scene()!)!.ref, setters[silent] as 'muted' | 'weight');
  toast(bound < 0 ? tr('keys.not_here') : tr('bones.pose.bound', { name: boneLabelIn(chainsOf(layer), b), what: valueName('bone', properties[bound]) }));
}
const held = (p: PoseProperty, v: number, added: boolean) => Math.min(MOST[p], Math.max(p.startsWith('scale') && !added ? 0 : -MOST[p], v));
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
export const PROPERTIES: Record<Way, readonly PoseProperty[]> = { turn: ['rotation'], move: ['x', 'y'] };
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
  // What the bone changes by from where it was, `by` of each property. At a weight below 1 a track's own value has more places.
  const put = (by: number[]) => live.step(setters.filter(can).flatMap((s, i) => s.set(+held(properties[i], s.now + by[i] * s.per, !!s.added).toFixed(DIGITS[properties[i]] + (s.per > 1 ? 2 : 0)))));
  const total = setters.filter(can).map(s => s.total);
  return {
    to(q, kept) {
      if (round) {
        const at = inBox(layer.id, q, size);
        if (!at) return;
        const by = round(at);
        return put([kept ? Math.round((total[0] + by) / SNAP) * SNAP - total[0] : by]);
      }
      const dx = q.x - p!.x, dy = q.y - p!.y, along = Math.abs(dx) >= Math.abs(dy);
      const at = inBox(layer.id, kept ? { x: p!.x + (along ? dx : 0), y: p!.y + (along ? 0 : dy) } : q, size);
      if (!at) return;
      const [x, y] = moving(parent, box, from!, at);
      put([x, y]);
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
      put([...sum]);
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
// where it rests there already. No key frame is taken away. Of a property whose additive track takes what is posed, that
// track comes to nothing there, and what sets the property stays.
export function restEdits(s: ProjectScene, layer: SceneLayer, bones: BoneAt[], auto: boolean): { edits: Edit[]; missed: boolean } {
  const edits: Edit[] = [];
  let missed = false;
  for (const b of bones) {
    const id = holderOf(layer, b), bone = layer.bones?.find(x => x.id === boneKey(b.chain, b.at));
    for (const p of bone ? POSE : []) {
      const into = targetOf({ id, property: p }, s), t = into ?? trackOf(s, { id, property: p }), rest = into ? 0 : REST[p];
      if (t && Math.abs(+valueNow(t, s) - rest) < 1e-6) continue;
      if (!t && bone!.values[p] === undefined) continue;
      // A fixed value is let go of, with automatic keying on too: there is nothing to come back from later.
      const set = setterOf(s, id, bone, p, auto && !!t);
      if (can(set)) edits.push(...set.set(rest));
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
  const id = holderOf(now.layer, now.bone), keyed = POSE.filter(p => targetOf({ id, property: p }, s) ?? trackOf(s, { id, property: p })), bone = now.layer.bones?.find(b => b.id === boneKey(now.bone.chain, now.bone.at));
  const setters = (keyed.length ? keyed : ['rotation' as const]).map(p => setterOf(s, id, bone, p, true)), open = setters.filter(can);
  if (open.length) void edit(open.flatMap(x => x.set(x.now)));
  else refuse(now.layer, now.bone, ['rotation'], setters);
  return true;
}
