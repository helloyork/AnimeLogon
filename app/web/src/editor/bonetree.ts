// The bones of a layer one by one, in the tree they make: a chain is so many bones each hanging from the one before
// it, the first from a bone of another chain or from nothing (types.ts BoneChain). Here a bone is its chain and its
// place in it, from 0; the scene names it "<chain>-<n>" from 1 (app/src/rigedit.h). Pure.
import type { BoneChain } from '../types';

export interface BoneAt { chain: string; at: number }
export const boneKey = (chain: string, at: number) => `${chain}-${at + 1}`;
export const sameBone = (a: BoneAt | null, b: BoneAt | null) => a?.chain === b?.chain && a?.at === b?.at;
export const countOf = (c: BoneChain) => c.joints.length - 1;

// The bone an id names among these chains, or null: a shape's, or one there is none of.
export function boneNamed(chains: BoneChain[], id: string): BoneAt | null {
  const m = /^(.+)-(\d+)$/.exec(id), c = m && chains.find(x => x.id === m[1]), at = m ? +m[2] - 1 : -1;
  return c && at >= 0 && at < countOf(c) ? { chain: c.id, at } : null;
}
// What a bone is called: by the person, or by its chain and its place in it ("Hair 2", "Bones 7-2"); the only one of a
// chain is the chain.
export function boneLabel(c: BoneChain, at: number): string {
  const own = c.bones?.[at];
  if (countOf(c) === 1) return c.named || !own ? c.name : own;
  return own || `${c.name}${/\d$/.test(c.name) ? '-' : ' '}${at + 1}`;
}
export const boneLabelIn = (chains: BoneChain[], b: BoneAt) => {
  const c = chains.find(x => x.id === b.chain);
  return c ? boneLabel(c, b.at) : boneKey(b.chain, b.at);
};
// What a bone hangs from, or null.
export function parentOf(chains: BoneChain[], b: BoneAt): BoneAt | null {
  if (b.at > 0) return { chain: b.chain, at: b.at - 1 };
  const c = chains.find(x => x.id === b.chain);
  return c?.on ? { chain: c.on, at: c.bone } : null;
}
// The bone a chain hangs from, where the chain begins at that bone's end; or null. In places of the layer's box.
const TOGETHER = 0.01;
export function endsAt(chains: BoneChain[], chain: string): BoneAt | null {
  const c = chains.find(x => x.id === chain), on = c?.on ? chains.find(x => x.id === c.on) : undefined, end = on?.joints[c!.bone + 1], first = c?.joints[0];
  return end && first && Math.hypot(end[0] - first[0], end[1] - first[1]) < TOGETHER ? { chain: c!.on, at: c!.bone } : null;
}
// Whether `b` is `of` or hangs from it, however far down.
export function isUnder(chains: BoneChain[], b: BoneAt, of: BoneAt): boolean {
  for (let x: BoneAt | null = b, n = 0; x && n < 4096; x = parentOf(chains, x), n++) if (sameBone(x, of)) return true;
  return false;
}
export const allBones = (chains: BoneChain[]): BoneAt[] => chains.flatMap(c => Array.from({ length: countOf(c) }, (_, at) => ({ chain: c.id, at })));
// What hangs from a bone directly.
export const childrenOf = (chains: BoneChain[], b: BoneAt) => allBones(chains).filter(x => sameBone(parentOf(chains, x), b));
// What a bone can hang from: any that does not hang from it.
export const parentsOf = (chains: BoneChain[], b: BoneAt) => allBones(chains).filter(x => !isUnder(chains, x, b));
