// The bones of a layer of the project's picture, in chains as the person draws them, and the edits sent for them
// (app/src/rigedit.h Make). The native side makes the mesh and the weights; here are only lines of joints.
// Places are in the layer's box, 0 to 1 across and down.
import { tn } from '../i18n';
import { newGesture } from '../preview';
import { toast } from '../store';
import type { BoneChain, ProjectAnswer, ProjectScene, SceneBone, SceneLayer, SceneMotion } from '../types';
import { strengthsOf } from './strengths';
import { trackAdd, type Ease, type TrackRef } from './tracks';
import { ask, chainsOf, edit, findLayer, sayLoosened, scene, selectedLayer, type Edit, type Values } from './scene';

/* --- what there is --- */
// What the person's name for a chain is kept under.
export const chainName = (layer: SceneLayer, chain: string) => `${layer.attributes.rig}/${chain}`;
// The layer whose bones are worked on: a picture that is selected, or the background while nothing is.
export function boneLayer(): SceneLayer | undefined {
  const layer = selectedLayer();
  return layer?.kind === 'layer' ? layer : undefined;
}
// The pictures there are, the topmost first.
export function pictures(): SceneLayer[] {
  const walk = (list: SceneLayer[]): SceneLayer[] => list.flatMap(l => (l.kind === 'group' ? walk(l.layers ?? []) : l.kind === 'layer' ? [l] : []));
  return walk(scene()?.layers ?? []).reverse();
}
// What holds the rest of the figure: laid by itself, and once the person has changed it.
export const holds = (chain: BoneChain) => chain.id === 'rest' || chain.id === 'torso';

// What is said of a chain is said of its first bone, which the others hang from.
export const rootOf = (chain: string) => `${chain}-1`;
export const boneId = (layer: SceneLayer, chain: string) => `${layer.id}/${rootOf(chain)}`;
export function boneOf(layer: SceneLayer, chain: string): SceneBone {
  return layer.bones?.find(b => b.id === rootOf(chain)) ?? { id: rootOf(chain), values: {}, sways: false, motions: [] };
}

/* --- swaying --- */
// So many swings make up a period, after which everything repeats: an irregular sway needs some.
const SWINGS = 3;
export const WINDS = strengthsOf('sway', 'sway')!;
const USUAL: Values = { ...WINDS[1][1], swings: SWINGS, lag: 0.35, irregularity: 0.35 };
// Strands side by side swing a little apart. How far, in swings, and another irregularity.
const APART = 0.13;
const apart = (n: number): Values => ({ phase: +((n * APART) % 1).toFixed(2), seed: n });

// How the next strand sways: as the one before it, and a little after it.
export function nextSway(layer: SceneLayer): Values {
  const chains = chainsOf(layer).map(c => ({ c, b: boneOf(layer, c.id) })).filter(x => x.b.sways), last = chains.at(-1)?.b.values;
  const values: Values = { ...USUAL };
  for (const name of ['strength', 'period', 'swings', 'lag', 'irregularity', 'lean']) {
    const v = last?.['sway.' + name];
    if (v !== undefined && !v.startsWith('$')) values[name] = +v;
  }
  return { ...values, ...apart(chains.length) };
}
const named = (values: Values) => Object.fromEntries(Object.entries(values).map(([k, v]) => ['sway.' + k, v]));
export const startSway = (layer: SceneLayer, chain: string) => edit([{ do: 'boneSet', id: boneId(layer, chain), values: named(nextSway(layer)) }]);
export const stopSway = (layer: SceneLayer, chain: string) => edit([{ do: 'boneSet', id: boneId(layer, chain), values: { sway: null } }]);

// The chains that hang where this one does and bend as it does: the strands beside it.
export const beside = (layer: SceneLayer, chain: BoneChain) => chainsOf(layer).filter(c => c.id !== chain.id && c.on === chain.on && c.stiff === chain.stiff && !holds(c));
// They sway as it does: its sway's values and what moves them, each keeping its own phase and seed, so that they stay
// apart as they were (one that did not sway yet takes the place the next strand would). One step to undo; it is said
// which were changed.
export async function swayBeside(layer: SceneLayer, chain: BoneChain) {
  const others = beside(layer, chain), edits = swayBesideEdits(layer, chain);
  if (!edits.length) return null;
  const a = await edit(edits, { step: swayBesideStep(layer, chain) });
  if (a.ok) toast(tn('bones.sway.beside_done', others.length, { name: others[0]?.name ?? '' }));
  return a;
}
// What undo and redo call it: what it did, to how many.
export function swayBesideStep(layer: SceneLayer, chain: BoneChain): string {
  const others = beside(layer, chain);
  return tn('step.sway_beside', others.length, { name: others[0]?.name ?? '' });
}
// An additive track on another bone is one of its own.
const addedCopy = (id: string, m: SceneMotion): Edit => trackAdd(id, m.property, {
  ...(m.weight !== undefined && !m.weight.startsWith('$') ? { weight: +m.weight } : {}), ...(m.clip ? { clip: m.clip } : {}), ...(scene()?.tracks?.[m.id!]?.name ? { name: scene()!.tracks![m.id!].name } : {}),
  keys: (m.keys ?? []).map(k => ({ ...k, at: +k.at, ease: k.ease as Ease | undefined })),
});
export function swayBesideEdits(layer: SceneLayer, chain: BoneChain): Edit[] {
  const of = boneOf(layer, chain.id), edits: Edit[] = [];
  const own = (property: string) => property === 'sway.phase' || property === 'sway.seed';
  const copied = Object.fromEntries(Object.entries(of.values).filter(([k]) => k.startsWith('sway.') && !own(k)));
  let next = chainsOf(layer).filter(c => boneOf(layer, c.id).sways).length;
  for (const c of beside(layer, chain)) {
    const id = boneId(layer, c.id), was = boneOf(layer, c.id);
    const keep = was.sways ? { 'sway.phase': was.values['sway.phase'] ?? null, 'sway.seed': was.values['sway.seed'] ?? null } : named(apart(next++));
    edits.push(
      ...(was.sways ? [{ do: 'boneSet', id, values: { sway: null } }] : []),
      { do: 'boneSet', id, values: { ...copied, ...Object.fromEntries(Object.entries(keep).filter(([, v]) => v !== null)) } },
      ...of.motions.filter(m => m.property.startsWith('sway.') && !own(m.property)).map(motion => (motion.add === 'true' ? addedCopy(id, motion) : { do: 'motionAdd', id, motion })),
      // A sibling's own phase or seed that moves, moves still.
      ...(was.sways ? was.motions.filter(m => own(m.property)).map(motion => ({ do: 'motionAdd', id, motion })) : []),
    );
  }
  return edits;
}

/* --- a body --- */
// What a chain that bends only at its joints does by itself, drawn from below upwards: the last bone is the head, the one
// before it the chest. A breath widens and lifts the chest, and the head takes back what it would grow by; the
// head sways on the neck. `amount` is the amplitude a motion has when the body's is 1.
interface Part { bone: 'head' | 'chest'; property: string; amount: number }
export interface BodyMotion { parts: Part[]; kind: 'wave' | 'wander'; amplitude: number; period: number }
export const BREATH: BodyMotion = {
  kind: 'wave', amplitude: 0.012, period: 4.5,
  parts: [{ bone: 'chest', property: 'scale-x', amount: 1 }, { bone: 'chest', property: 'scale-y', amount: 1 }, { bone: 'head', property: 'scale-x', amount: -1 }, { bone: 'head', property: 'scale-y', amount: -1 }],
};
export const HEAD: BodyMotion = { kind: 'wander', amplitude: 1.5, period: 6, parts: [{ bone: 'head', property: 'rotation', amount: 1 }] };
export const isBody = (chain: BoneChain) => chain.stiff && chain.joints.length > 2;

// Where its motions are: they stay with their bones when the chain gets other ones, so they are looked for.
const bonesOf = (layer: SceneLayer, chain: BoneChain) => (layer.bones ?? []).filter(b => b.id.replace(/-\d+$/, '') === chain.id);
const belongs = (m: BodyMotion, x: SceneMotion) => x.kind === m.kind && m.parts.some(p => p.property === x.property);
export function bodyMotion(layer: SceneLayer, chain: BoneChain, m: BodyMotion): { amplitude: number; period: number } | null {
  const all = bonesOf(layer, chain).flatMap(b => b.motions).filter(x => belongs(m, x));
  return all.length ? { amplitude: Math.max(...all.map(x => Math.abs(+x.amplitude!))), period: +all[0].period! } : null;
}
export function setBodyMotion(layer: SceneLayer, chain: BoneChain, m: BodyMotion, to: { amplitude?: number; period?: number }): Edit[] {
  return bonesOf(layer, chain).flatMap(b => b.motions.flatMap((x, at) => (belongs(m, x)
    ? [{ do: 'motionSet', id: `${layer.id}/${b.id}`, at, motion: { ...x, amplitude: to.amplitude === undefined ? x.amplitude : +x.amplitude! < 0 ? -to.amplitude : to.amplitude, period: to.period ?? x.period } }] : [])));
}
// Whether what moves a value by itself is a body's, set with the rest of it.
export function isBodyMotion(m: SceneMotion, ref: TrackRef, s: ProjectScene): boolean {
  const slash = ref.id.indexOf('/'), layer = slash > 0 ? findLayer(ref.id.slice(0, slash), s)?.layer : undefined;
  const chain = layer && chainsOf(layer, s).find(c => c.id === ref.id.slice(slash + 1).replace(/-\d+$/, ''));
  return !!chain && isBody(chain) && [BREATH, HEAD].some(b => belongs(b, m));
}
// The values it moves, by the bones that have them.
export const motionsOfBody = (layer: SceneLayer, chain: BoneChain, m: BodyMotion) =>
  bonesOf(layer, chain).flatMap(b => [...new Set(b.motions.filter(x => belongs(m, x)).map(x => x.property))].map(property => ({ id: `${layer.id}/${b.id}`, property })));
export function turnBodyMotion(layer: SceneLayer, chain: BoneChain, m: BodyMotion, on: boolean) {
  const n = chain.joints.length - 1;
  return edit(on
    ? m.parts.map(p => ({ do: 'motionAdd', id: `${layer.id}/${chain.id}-${p.bone === 'head' ? n : n - 1}`, motion: { kind: m.kind, property: p.property, amplitude: p.amount * m.amplitude, period: m.period } }))
    : bonesOf(layer, chain).flatMap(b => b.motions.map((x, at) => ({ x, at })).filter(({ x }) => belongs(m, x)).reverse().map(({ at }) => ({ do: 'motionRemove', id: `${layer.id}/${b.id}`, at }))));
}

/* --- edits --- */
// One step to undo. The answer comes once the weights are made and the scene has them.
// `says` is what is said once it is done, with undo beside it.
export async function bend(layer: string, edits: Edit[], gesture = newGesture(), says = ''): Promise<ProjectAnswer> {
  const was = scene(), a = await ask('projectRig', { layer, edits, gesture });
  if (a.ok) sayLoosened(was, says);
  else if (a.why) toast(a.why);
  return a;
}
