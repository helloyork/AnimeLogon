// The physics of a chain of bones (app/src/sceneedit.h SetPhysics): what is set of it, the additive tracks the native side
// keeps in step with it, and the edits for both. Like its sway, it is said of the chain's first bone.
import { t as tr, tn } from '../i18n';
import { newGesture } from '../preview';
import { toast } from '../store';
import type { BoneChain, BonePhysics, ProjectScene, SceneLayer } from '../types';
import { beside, boneId } from './rig';
import { edit, type Edit } from './scene';
import type { Strengths } from './strengths';
import { motionsOf, SWAY } from './sheet';
import { bake, trackSet, tracksOf, type TrackRef } from './tracks';

export type Nature = Pick<BonePhysics, 'stiffness' | 'air' | 'gravity' | 'inertia' | 'wind'>;
export const NATURE: (keyof Nature)[] = ['stiffness', 'air', 'gravity', 'inertia', 'wind'];
// What hangs from a figure, by how it hangs. Hair and cloth are drawn through the air and come to rest; what springs back
// - an ornament on a wire, a tuft of hair that stands up - is stiff and has little of the air. The wind is the author's.
export const HANGS: Strengths = [
  ['physics.long_hair', { stiffness: 0.15, air: 0.5, gravity: 1, inertia: 1 }],
  ['physics.short_hair', { stiffness: 0.45, air: 0.5, gravity: 0.8, inertia: 1 }],
  ['physics.scarf', { stiffness: 0.05, air: 0.75, gravity: 0.8, inertia: 1 }],
  ['physics.spring', { stiffness: 0.9, air: 0.1, gravity: 0, inertia: 1 }],
];

export const physicsOf = (s: ProjectScene | null | undefined, layer: SceneLayer, chain: BoneChain): BonePhysics | undefined => s?.physics?.[boneId(layer, chain.id)];
export const physicsSet = (layer: SceneLayer, chain: string, values: Partial<Nature>): Edit => ({ do: 'physicsSet', id: boneId(layer, chain), values, name: tr('bones.physics') });
export const physicsRemove = (layer: SceneLayer, chain: string, keep = false): Edit => ({ do: 'physicsRemove', id: boneId(layer, chain), ...(keep ? { keep } : {}) });

// A chain's physics begins as that of the chain before it that has some.
export function nextNature(s: ProjectScene | null | undefined, layer: SceneLayer): Partial<Nature> {
  const last = Object.entries(s?.physics ?? {}).filter(([id]) => id.startsWith(layer.id + '/')).at(-1)?.[1];
  return last ? natureOf(last) : {};
}
export const natureOf = (p: BonePhysics): Nature => ({ stiffness: p.stiffness, air: p.air, gravity: p.gravity, inertia: p.inertia, wind: p.wind });

// The chains beside it hang as it does (rig.ts beside), in one step to undo; it is said which were changed.
export const physicsBesideEdits = (layer: SceneLayer, chain: BoneChain, p: BonePhysics): Edit[] => beside(layer, chain).map(c => physicsSet(layer, c.id, natureOf(p)));
export async function physicsBeside(layer: SceneLayer, chain: BoneChain, p: BonePhysics) {
  const others = beside(layer, chain);
  if (!others.length) return;
  const a = await edit(physicsBesideEdits(layer, chain, p), { step: tn('step.physics_beside', others.length, { name: others[0].name }) });
  if (a.ok) toast(tn('bones.physics.beside_done', others.length, { name: others[0].name }));
}

/* --- how much of it there is --- */
// The tracks it has made, in the order of their bones, and what is said of their weights: one value where it is the same for
// all of them and nothing moves it, else null: each track has its own then, in the rows under its bone's rotation.
export function tracksMade(s: ProjectScene, p: BonePhysics): { ref: TrackRef; weight: string; moved: boolean }[] {
  const all = tracksOf(s);
  return p.tracks.flatMap(id => {
    const t = all.find(x => x.ref.track === id);
    return t ? [{ ref: t.ref, weight: t.motion.weight ?? '1', moved: motionsOf(s, t.ref.id).some(m => m.property === `${id}.weight`) }] : [];
  });
}
export function weightOfAll(s: ProjectScene, p: BonePhysics): string | null {
  const made = tracksMade(s, p);
  return made.length && made.every(m => !m.moved && m.weight === made[0].weight) ? made[0].weight : null;
}
export const weighAll = (s: ProjectScene, p: BonePhysics, weight: number): Edit[] => tracksMade(s, p).map(m => trackSet(m.ref, { weight: weight === 1 ? null : weight }));

// Exposed to whoever uses the theme: one setting that the weight of every one of them takes. Its id is known once it is
// made, so the others take it in a second message of the same gesture, which is the same step to undo.
export async function exposeWeight(s: ProjectScene, p: BonePhysics, label: string, weight: string) {
  const made = tracksMade(s, p), gesture = newGesture(), step = tr('step.bind', { name: label });
  if (!made.length) return;
  const a = await edit([{ do: 'setting', kind: 'number', label: label.slice(0, 40), default: weight, min: 0, max: 1, step: 0.01, on: made[0].ref.id, name: `${made[0].ref.track}.weight` }], { gesture, step });
  const id = a.made?.[0];
  if (a.ok && id && made.length > 1) await edit(made.slice(1).map(m => ({ do: 'settingPlace', id, on: m.ref.id, name: `${m.ref.track}.weight` })), { gesture, step });
}
export const concealWeight = (s: ProjectScene, p: BonePhysics, setting: string, label: string) =>
  edit(tracksMade(s, p).map(m => ({ do: 'settingUnplace', id: setting, on: m.ref.id, name: `${m.ref.track}.weight`, drop: true })), { step: tr('step.bind', { name: label }) });

/* --- what it was worked out from --- */
// Waves and the like that do not come round with the main timeline, made key frames of it, which do. A clip that plays at
// its own length is the author's to change.
export function looseBakes(s: ProjectScene, p: BonePhysics): Edit[] {
  return p.loose.flatMap(({ id, property }) => {
    const can = property === SWAY || motionsOf(s, id).some(m => m.property === property && (m.kind === 'wave' || m.kind === 'wander'));
    return can ? [bake(id, property, { add: true, name: tr(property === SWAY ? 'bones.sway' : 'moves.by_wave') })] : [];
  });
}
