// A layer's bones changed one at a time: hung from another bone, taken out, and named. What the person is not looking
// at but loses or finds elsewhere afterwards, the key frames of what was taken out and the bones that hung from it, is
// said, with undo beside it.
import { t as tr } from '../i18n';
import { select, toast } from '../store';
import type { ProjectScene, SceneLayer } from '../types';
import { setBoneTool } from './bonetool';
import { allBones, boneKey, boneLabel, boneLabelIn, childrenOf, countOf, parentOf, sameBone, type BoneAt } from './bonetree';
import { pickBone } from './posing';
import { bend, chainName } from './rig';
import { chainsOf, scene } from './scene';
import { tracksOf } from './tracks';

// What a bone's name is kept under: the only one of a chain goes by the chain's (bonetree.ts boneLabel).
export function boneNameKey(layer: SceneLayer, b: BoneAt): string {
  const c = chainsOf(layer).find(x => x.id === b.chain);
  return chainName(layer, c && countOf(c) > 1 ? 'bone:' + boneKey(b.chain, b.at) : b.chain);
}

// Hung from `on`, or from nothing. One from inside a chain takes those after it along, as a chain of their own.
export async function hangBone(layer: SceneLayer, b: BoneAt, on: BoneAt | null) {
  const a = await bend(layer.id, [{ do: 'parent', chain: b.chain, at: b.at, on: on?.chain ?? '', bone: on?.at ?? 0 }]);
  if (a.ok && a.made[0]) pickBone(layer.id, { chain: a.made[0], at: 0 });
  return a;
}

// How many key frames go with these bones, how many others hung from them, and from what those hang now.
export function goneWith(s: ProjectScene, layer: SceneLayer, gone: BoneAt[]) {
  const chains = chainsOf(layer, s), ids = new Set(gone.map(b => `${layer.id}/${boneKey(b.chain, b.at)}`));
  const keys = tracksOf(s).filter(t => ids.has(t.ref.id)).reduce((n, t) => n + (t.motion.keys?.length ?? 0), 0);
  const children = gone.flatMap(b => childrenOf(chains, b)).filter(b => !gone.some(g => sameBone(g, b))).length;
  return { keys, children, on: gone.length ? parentOf(chains, gone[0]) : null };
}
async function takeOut(layer: SceneLayer, gone: BoneAt[], name: string, edit: { do: string } & Record<string, unknown>) {
  const s = scene(), chains = chainsOf(layer);
  if (!s) return false;
  const { keys, children, on } = goneWith(s, layer, gone), parent = on ? boneLabelIn(chains, on) : tr('unit.none');
  const a = await bend(layer.id, [edit]);
  if (!a.ok) return false;
  if (keys || children) {
    toast(tr(keys && children ? 'bones.gone.both' : keys ? 'bones.gone.keys' : 'bones.gone.children', { name, keys, children, parent }), { label: tr('edit.undo'), op: 'undo' });
  }
  return true;
}
// A whole chain.
export async function removeChain(layer: SceneLayer, chain: string) {
  const c = chainsOf(layer).find(x => x.id === chain);
  if (c && await takeOut(layer, allBones([c]), countOf(c) === 1 ? boneLabel(c, 0) : c.name, { do: 'remove', chains: [chain] })) select(layer.id);
}
// One bone: what hung from it hangs from its parent, and in a chain the one before it reaches on to the next.
export async function dropBone(layer: SceneLayer, b: BoneAt) {
  const c = chainsOf(layer).find(x => x.id === b.chain);
  if (!c) return;
  if (countOf(c) === 1) return removeChain(layer, b.chain);
  if (await takeOut(layer, [b], boneLabel(c, b.at), { do: 'drop', chain: b.chain, at: b.at })) setBoneTool({ joint: null, bone: Math.max(0, b.at - 1) });
}
