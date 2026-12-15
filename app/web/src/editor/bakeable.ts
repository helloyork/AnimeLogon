// What moves a value by itself and can be made key frames (BakeKeys.tsx): waves, wanders, a breath, a chain's sway. Not what
// does not go by time alone: where a setting says some of it, or motions move a sway's own values.
import type { BoneChain, ProjectScene, SceneLayer, SceneMotion } from '../types';
import { boneKey, countOf } from './bonetree';
import { boneId, boneOf, motionsOfBody, type BodyMotion } from './rig';
import { motionsOf, SWAY } from './sheet';
import type { TrackRef } from './tracks';

// What is to be made key frames: the values it moves; how long it takes to come round, 0 for never; and whether something
// sets one of them already, so that only an additive track is left.
export interface Bakeable { of: TrackRef[]; period: number; set: boolean }
const fixed = (m: SceneMotion) => [m.amplitude, m.period, m.phase].every(v => !v?.startsWith('$'));
const isSet = (s: ProjectScene, of: TrackRef[]) => of.some(r => motionsOf(s, r.id).some(m => m.property === r.property && (m.kind === 'drive' || (m.kind === 'keys' && m.add !== 'true'))));

// The waves and wanders of one value, which all go together.
export function wavesOf(s: ProjectScene, ref: TrackRef): Bakeable | null {
  const waves = motionsOf(s, ref.id).filter(m => m.property === ref.property && (m.kind === 'wave' || m.kind === 'wander'));
  if (!waves.length || !waves.every(fixed)) return null;
  const periods = new Set(waves.map(m => (m.kind === 'wave' ? Math.max(0.05, +(m.period ?? 1)) : 0)));
  return { of: [ref], period: periods.size === 1 ? [...periods][0] : 0, set: isSet(s, [ref]) };
}
// A chain's breath or the sway of its head: the bones it moves.
export function bodyOf(s: ProjectScene, layer: SceneLayer, chain: BoneChain, m: BodyMotion): Bakeable | null {
  const all = motionsOfBody(layer, chain, m).map(ref => ({ ref, waves: wavesOf(s, ref) }));
  if (!all.length || all.some(x => !x.waves)) return null;
  const periods = new Set(all.map(x => x.waves!.period));
  return { of: all.map(x => x.ref), period: periods.size === 1 ? [...periods][0] : 0, set: all.some(x => x.waves!.set) };
}
// A chain's sway, which turns every bone of it.
export function swayOf(s: ProjectScene, layer: SceneLayer, chain: BoneChain, period: number): Bakeable | null {
  const bone = boneOf(layer, chain.id);
  if (!bone.sways || bone.motions.some(m => m.property.startsWith('sway.')) || Object.entries(bone.values).some(([k, v]) => k.startsWith('sway.') && v.startsWith('$'))) return null;
  const turned = Array.from({ length: countOf(chain) }, (_, at) => ({ id: `${layer.id}/${boneKey(chain.id, at)}`, property: 'rotation' }));
  return { of: [{ id: boneId(layer, chain.id), property: SWAY }], period, set: isSet(s, turned) };
}

// Whether something that takes `period` seconds comes round a whole number of times in the main timeline.
export function divides(period: number, length: number): boolean {
  const times = length / period;
  return times > 0.999 && Math.abs(times - Math.round(times)) < 1e-3;
}
