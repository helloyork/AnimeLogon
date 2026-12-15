// The tools that make an area of the project's picture: where an effect or a layer is seen (the brush), or what is
// to be cut out of a picture as a layer of its own. Which is in use, what it is set to, and what it works on. Kept
// apart from the page's state, as the bone tool is (bonetool.ts); one of them all is in use at a time.
import { useSyncExternalStore } from 'react';
import { newGesture } from '../preview';
import { getState, select, subscribe, toast } from '../store';
import type { ProjectAnswer, SceneLayer } from '../types';
import { boneTool, leaveBones, onBones, type MeshMask } from './bonetool';
import { sized } from './brush';
import { maskSize } from './ready';
import { ask, canAnimate, effectOf, EMIT, groundOf, scene, selectedLayer } from './scene';

export type AreaWay = 'pick' | 'paint' | 'erase';
// How the area is shown: tinted, or in its own colors with the rest greyed and dark. What is to be cut out is judged
// by its own colors; where an effect shows, the picture around it has to stay as it is.
export type AreaLook = 'tint' | 'dim';
export interface AreaTool {
  on: '' | 'brush' | 'cut';
  way: AreaWay;
  shown: boolean;    // the area is shown
  view: Record<'brush' | 'cut', AreaLook>;
  size: number;      // the brush's radius as a part of the picture's longer side
  softness: number;
  strength: number;
  keep: boolean;     // a stroke keeps to what it began on
  fill: boolean;     // what is behind a layer cut out is filled
  working: number;   // what the native side has been asked for and has not answered
}
// Where the brush paints where particles are born, rather than a mask: that layer's id and EMIT, while it does.
let born = '';
let tool: AreaTool = { on: '', way: 'pick', shown: true, view: { brush: 'tint', cut: 'dim' }, size: 0.02, softness: 0.3, strength: 1, keep: true, fill: true, working: 0 };
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const areaTool = () => tool;
export const useAreaTool = () => useSyncExternalStore(listen, areaTool);
export const onArea = listen;
export function setAreaTool(change: Partial<AreaTool>) {
  if (change.on === '') born = '';
  tool = { ...tool, ...change };
  listeners.forEach(f => f());
}
export const AREA_SIZES = { least: 0.001, most: 0.3 };
export const sizeArea = (by: number) => setAreaTool({ size: sized(tool.size, by, AREA_SIZES) });

/* --- what it works on --- */
// `on` is a layer or an effect, or where a particles layer's particles are born ("<layer>#emit"); `chosen`: not its
// mask, but what is being chosen of it to be cut out; `mesh`: not its mask, but one of those the mesh of its rig is made
// with, which the bone tool paints with this brush (bonetool.ts).
export interface AreaRef { on: string; chosen: boolean; mesh: '' | MeshMask; layer: SceneLayer }
// With none of these tools in use, the mesh's mask while the bone tool works on it.
export function areaRef(of: AreaTool['on'] | 'mesh' = tool.on || (meshPainted() ? 'mesh' : '')): AreaRef | null {
  const { part } = getState().sel, ground = groundOf(), layer = selectedLayer();
  if (!of || !layer) return null;
  if (of === 'mesh') return layer.kind === 'layer' && layer.attributes.rig ? { on: layer.id, chosen: false, mesh: boneTool().mask, layer } : null;
  if (born && of === 'brush') return layer.kind === 'particles' && born === layer.id + EMIT ? { on: born, chosen: false, mesh: '', layer } : null;
  if (of === 'cut') return layer.kind === 'layer' ? { on: layer.id, chosen: true, mesh: '', layer } : null;
  // The background itself is seen everywhere: only its effects have an area. Other layers, groups and particles
  // among them, have a mask of their own.
  const effect = effectOf(layer, part);
  if (!effect && layer === ground) return null;
  return { on: effect?.id ?? layer.id, chosen: false, mesh: '', layer };
}
// Whether the bone tool paints a mask of the mesh: then that is the area worked on.
export const meshPainted = () => boneTool().on && boneTool().mode === 'mesh';
// Two refs to the same area.
export const sameArea = (a: { on: string; chosen: boolean; mesh?: string } | null | undefined, b: { on: string; chosen: boolean; mesh?: string } | null | undefined) =>
  !!a && !!b && a.on === b.on && a.chosen === b.chosen && (a.mesh ?? '') === (b.mesh ?? '');
// The size of an area that is not there yet.
export function areaSize(ref: AreaRef) {
  const s = scene();
  return s ? maskSize(ref.layer, s) : { width: 0, height: 0 };
}

/* --- taken and put away --- */
// A picture that is not animated yet becomes so. With `area` "<layer>#emit" the brush paints where that particles
// layer's particles are born.
export async function takeArea(on: 'brush' | 'cut', area = '') {
  if (!scene()) {
    if (!canAnimate() || !(await ask('projectAnimate', { gesture: newGesture() })).ok) return;
  }
  born = on === 'brush' && area.endsWith(EMIT) ? area : '';
  // With something selected that is no picture, the background is meant.
  if (on === 'cut' && !areaRef('cut')) select(null);
  if (!areaRef(on)) return;
  if (boneTool().on) leaveBones();
  setAreaTool({ on, way: on === 'cut' ? 'pick' : 'paint' });
  painting = areaRef(on)?.on ?? '';
}
export const leaveArea = () => { if (tool.on) setAreaTool({ on: '' }); };

// Put away when what is selected has no area, and when what it painted is gone, as an effect is by undo: it would go
// on to paint the layer the effect was on.
let was = getState().sel, painting = '';
const there = (area: string) => {
  const id = area.endsWith(EMIT) ? area.slice(0, -EMIT.length) : area;
  const look = (list: SceneLayer[]): boolean => list.some(l => l.id === id || l.effects.some(e => e.id === id) || (!!l.layers && look(l.layers)));
  return look(scene()?.layers ?? []);
};
subscribe(() => {
  const { sel } = getState();
  if (tool.on && (!scene() || (sel !== was && !areaRef()) || (painting && !there(painting)))) leaveArea();
  was = sel;
  painting = tool.on ? areaRef()?.on ?? '' : '';
});
onBones(() => { if (boneTool().on) leaveArea(); });

/* --- what is asked --- */
// Asked for and answered later, beside the rest: it is shown to be at work meanwhile. A refusal is said.
export async function working(op: string, args: Record<string, unknown>): Promise<ProjectAnswer> {
  setAreaTool({ working: tool.working + 1 });
  const a = await ask(op, { gesture: newGesture(), ...args });
  setAreaTool({ working: tool.working - 1 });
  if (!a.ok && a.why) toast(a.why);
  return a;
}
export function shapeArea(how: 'clear' | 'invert' | 'grow' | 'shrink' | 'feather' | 'holes' | 'specks', by = 0) {
  const ref = areaRef();
  return ref && working('projectShape', { on: ref.on, chosen: ref.chosen, mesh: ref.mesh, how, by, ...areaSize(ref) });
}
// What is chosen becomes a layer, which is selected, ready to be moved or given bones.
export async function cutOut() {
  const ref = areaRef('cut');
  if (!ref) return;
  const a = await working('projectCut', { layer: ref.on, fill: tool.fill });
  if (!a.ok || !a.made[0]) return;
  leaveArea();
  select(a.made[0]);
}
