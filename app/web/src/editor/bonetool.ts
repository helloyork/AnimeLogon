// Which tool works on the project's stage, and what the bone tool is set to. Kept apart from the page's state:
// what it shows changes with a joint that is picked, and nothing else of the page does.
import { useSyncExternalStore } from 'react';
import { newGesture } from '../preview';
import { getState, select, subscribe } from '../store';
import { boneLayer, holds, pictures } from './rig';
import { ask, bonePart, canAnimate, chainPart, chainsOf, findLayer, groundOf, scene } from './scene';

export type BoneMode = 'mesh' | 'adjust' | 'add' | 'weights';
export type Brush = 'raise' | 'lower' | 'smooth';
// The masks the mesh is made with (app/src/projectfolder.h MeshSetup): where its points lie closer together, and what the
// bones that sway may not move. They are painted as an area is, with that tool's brush (areatool.ts).
export type MeshMask = 'finer' | 'still';
export interface BoneTool {
  on: boolean;
  mode: BoneMode;
  parts: number;         // how many bones the next line becomes, 0 for as many as it needs
  stiff: boolean;        // and whether they bend only at their joints
  joint: number | null;  // of the selected chain
  // Painting weights: the brush, its radius as a part of the layer's longer side and what one pass does, and the
  // chains that keep what they have.
  brush: Brush;
  size: number;
  strength: number;
  locked: string[];
  // The mesh: shown over the picture in every mode, and in its own the mask that is painted.
  mesh: boolean;
  mask: MeshMask;
}
let tool: BoneTool = {
  on: false, mode: 'adjust', parts: 0, stiff: false, joint: null, brush: 'raise', size: 0.05, strength: 0.5, locked: [],
  mesh: false, mask: 'finer',
};
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const boneTool = () => tool;
export const useBoneTool = () => useSyncExternalStore(listen, boneTool);
export const onBones = listen;
export function setBoneTool(change: Partial<BoneTool>) {
  tool = { ...tool, ...change };
  listeners.forEach(f => f());
}

// The tool taken: on a layer without bones to draw the first. A picture that is not animated yet becomes so.
export async function takeBones() {
  if (!scene()) {
    if (!canAnimate()) return;
    if (!(await ask('projectAnimate', { gesture: newGesture() })).ok) return;
  }
  // With none picked, the picture on top is meant: the background has nothing cut out to sway.
  const layer = getState().sel.inst ? boneLayer() : undefined, first = pictures()[0];
  if (!layer && first && first.id !== groundOf()?.id) select(first.id);
  setBoneTool({ on: true, joint: null, mode: chainsOf(boneLayer()).length ? 'adjust' : 'add' });
}
// Weights are painted for one chain: with none picked, the first that moves. The mesh is the layer's: a chain picked is
// let go.
export function setBoneMode(mode: BoneMode) {
  const layer = boneLayer(), chains = chainsOf(layer);
  if (mode === 'weights' && layer && !chainPart(getState().sel.part)) {
    const first = chains.find(c => !holds(c)) ?? chains[0];
    if (first) select(layer.id, bonePart(first.id));
  }
  if (mode === 'mesh' && layer && chainPart(getState().sel.part)) select(layer.id);
  // Its own mode shows the mesh, which can be hidden there to see what is painted.
  setBoneTool({ mode, joint: null, ...(mode === 'mesh' && tool.mode !== 'mesh' ? { mesh: true } : {}) });
}
export const leaveBones = () => setBoneTool({ on: false, joint: null });

// A chain picked in the list is worked on with this tool, and it is put away where what is selected is no picture.
let was = getState().sel;
subscribe(() => {
  const { sel } = getState();
  if (tool.on && !scene()) leaveBones();
  if (sel === was) return;
  const other = sel.inst !== was.inst || sel.part !== was.part;
  if (sel.inst !== was.inst && tool.locked.length) setBoneTool({ locked: [] });
  was = sel;
  if (!other) return;
  if (chainPart(sel.part)) setBoneTool({ joint: null, ...(tool.on && tool.mode !== 'mesh' ? {} : { on: true, mode: 'adjust' }) });
  else if (tool.on) {
    if (sel.part || (sel.inst && findLayer(sel.inst)?.layer.kind !== 'layer')) leaveBones();
    // Without a chain there are no weights to paint.
    else setBoneTool({ joint: null, ...(tool.mode === 'weights' ? { mode: 'adjust' } : {}) });
  }
});

// Esc, after what is being drawn: out of the chain, then out of the tool. False when it is not in use.
export function escapeBones(): boolean {
  const { sel } = getState();
  if (!tool.on) return false;
  if (tool.joint !== null) setBoneTool({ joint: null });
  else if (chainPart(sel.part)) select(sel.inst);
  else leaveBones();
  return true;
}
