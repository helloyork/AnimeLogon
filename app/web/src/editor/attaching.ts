// Layers attached to another: to one of its bones, with which they go, or to its mesh, which bends them as it bends the
// layer (the scene's `attach`, "<layer>/<bone>" or "<layer>"). What can hold a layer, what that is called, and what is said
// when a change leaves some attached to nothing. Each is told of a scene it is given.
import type { ProjectScene, SceneLayer } from '../types';
import { allBones, boneKey, boneLabelIn, boneNamed } from './bonetree';
import { chainsOf, findLayer } from './scene';
import { layerName } from './scenewords';

export interface Attached { layer: string; bone: string }  // `bone` is empty for the mesh
export function attachedTo(layer: SceneLayer | undefined): Attached | null {
  const [on, bone = ''] = (layer?.attributes.attach ?? '').split('/');
  return on ? { layer: on, bone } : null;
}

// Whether a layer goes where `id` goes: it is that or in it, or attached to what is, as a group it is in may be.
function goesWith(s: ProjectScene, layer: string, id: string, seen = new Set<string>()): boolean {
  if (seen.has(layer)) return false;
  seen.add(layer);
  const at = findLayer(layer, s);
  return !!at && [...at.groups, at.layer].some(l => {
    const to = attachedTo(l);
    return l.id === id || (!!to && goesWith(s, to.layer, id, seen));
  });
}
// The layers these can all be attached to, the topmost first: those with bones that do not go with one of them, and in a
// group that is attached itself only those of that group (common/src/scenegraph.cpp Attaching).
export function holdersFor(s: ProjectScene, ids: string[]): SceneLayer[] {
  const walk = (list: SceneLayer[]): SceneLayer[] => list.flatMap(l => [...walk(l.layers ?? []), ...(l.kind === 'layer' && chainsOf(l, s).length ? [l] : [])]);
  const round = ids.map(id => findLayer(id, s)?.groups.filter(g => attachedTo(g)).at(-1)?.id);
  return walk(s.layers).reverse().filter(l => ids.every((id, i) => !goesWith(s, l.id, id) && (!round[i] || findLayer(l.id, s)!.groups.some(g => g.id === round[i]))));
}

// What a layer is attached to, in words: "Figure › Head", or the layer alone for its mesh. Empty for one that is not.
export function attachedName(layer: SceneLayer | undefined, s: ProjectScene): string {
  const to = attachedTo(layer), on = to && findLayer(to.layer, s)?.layer;
  if (!to || !on) return '';
  return to.bone ? `${layerName(on)} › ${boneName(on, to.bone, s)}` : layerName(on);
}
const boneName = (on: SceneLayer, id: string, s: ProjectScene) => {
  const chains = chainsOf(on, s), b = boneNamed(chains, id);
  return b ? boneLabelIn(chains, b) : id;
};
// The bones a layer can be attached to, as `attach` names them, with what they are called.
export function bonesFor(on: SceneLayer, s: ProjectScene): { id: string; name: string }[] {
  const chains = chainsOf(on, s);
  return allBones(chains).map(b => ({ id: boneKey(b.chain, b.at), name: boneLabelIn(chains, b) }));
}

// The layers that were attached and are attached to nothing now, though they are there still.
export function loosened(was: ProjectScene | null, now: ProjectScene | null): SceneLayer[] {
  if (!was || !now || was === now) return [];
  const walk = (list: SceneLayer[]): SceneLayer[] => list.flatMap(l => [l, ...walk(l.layers ?? [])]);
  return walk(was.layers).filter(l => attachedTo(l)).flatMap(l => findLayer(l.id, now)?.layer ?? []).filter(l => !attachedTo(l));
}
