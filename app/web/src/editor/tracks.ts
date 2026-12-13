// The keyframe tracks of a project's scene and the edits that change them (app/src/sceneedit.h SetKey and after),
// as plain data: what a track is called by, what its keys run along, and each edit as the native side takes it.
// Nothing here sends anything; editor/keyframes.ts does.
import type { ProjectScene, SceneClip, SceneLayer, SceneMotion } from '../types';
import type { Edit, Values } from './scene';

// A track: the keys of `property` on a layer (its id), a bone ("<layer>/<bone>") or the camera (editor/scene.ts
// CAMERA, or empty); `track` names an additive one, which is added to what sets the property rather than setting it.
// An effect's parameter is `<effect>.<parameter>` of the effect's layer; an additive track's weight `<track>.weight`.
export interface TrackRef { id: string; property: string; track?: string }
// Keys of a track, by their times in seconds, or along its input from its low end to its high one.
export interface KeysOf extends TrackRef { at: number[] }
// A key: where it is, what it is there (a number, or a colour #RRGGBB), how the curve runs from it to the next.
export type Ease = 'linear' | 'smooth' | 'in' | 'out' | 'step' | 'auto' | 'bezier';
// With "bezier", its control points as `bezier` or as `handles` (curves.ts).
export interface KeyValue { at: number; value?: string | number; ease?: Ease; bezier?: string; handles?: string }
// How keys move together, as a drag moves them from where they were when it began: by `by` seconds, scaled by
// `scale` about the moment `pivot`, their values by `value`. The native side holds them within their track's run
// and what the property takes.
export interface Shift { by?: number; scale?: number; pivot?: number; value?: number }

// The id the native side knows a holder by: the camera's is empty.
const holder = (id: string) => (id === '#camera' ? '' : id);
const head = (t: TrackRef) => ({ id: holder(t.id), property: t.property, ...(t.track ? { track: t.track } : {}) });
const keysOf = (keys: KeysOf[]) => keys.map(k => ({ ...head(k), at: k.at }));

/* --- the edits --- */
export const keySet = (t: TrackRef, key: KeyValue): Edit => ({ do: 'keySet', ...head(t), ...key });
export const keyRemove = (t: TrackRef, at: number[]): Edit => ({ do: 'keyRemove', ...head(t), at });
export const keysMove = (keys: KeysOf[], s: Shift): Edit => ({ do: 'keysMove', keys: keysOf(keys), shift: s.by ?? 0, scale: s.scale ?? 1, pivot: s.pivot ?? 0, value: s.value ?? 0 });
export const keysEase = (keys: KeysOf[], ease: Ease, bezier?: string): Edit => ({ do: 'keysEase', keys: keysOf(keys), ease, ...(bezier ? { bezier } : {}) });
// Into the clip of that id, or with an empty one back on the main timeline; with `fit` its keys spread over the
// new run as they lay over the old one, else kept where they are (refused when one would fall past its end).
export const trackClip = (t: TrackRef, clip: string, fit = false): Edit => ({ do: 'trackClip', ...head(t), clip, fit });
// An additive track of `property`, at `weight`, with keys (else one at 0 that adds nothing), in a clip or not.
export const trackAdd = (id: string, property: string, o: { weight?: number; clip?: string; keys?: KeyValue[]; name?: string } = {}): Edit => ({ do: 'trackAdd', id: holder(id), property, ...o });
export const trackSet = (t: TrackRef, values: { weight?: number | null; smoothing?: number | null }): Edit => ({ do: 'trackSet', ...head(t), values });
export const trackRemove = (t: TrackRef): Edit => ({ do: 'trackRemove', ...head(t) });
// Additive tracks that the stage, the previews and the theme leave out until they are not muted.
export const trackMute = (tracks: string[], muted: boolean): Edit => ({ do: 'trackMute', tracks, muted });
// A clip's `length`, `by`, `repeat`, `delay`, `gap`, `seed`, `smoothing` (types.ts SceneClip).
export const clipAdd = (values: Values = {}): Edit => ({ do: 'clipAdd', values });
export const clipSet = (clip: string, values: Values, fit = false): Edit => ({ do: 'clipSet', clip, values, fit });
export const clipRemove = (clip: string, fit = false): Edit => ({ do: 'clipRemove', clip, fit });
export const sceneLength = (length: number, fit = false): Edit => ({ do: 'sceneLength', length, fit });
// What moves the property without keys (a drive, waves, wanders; `sway`, of the bone a chain begins at) made keys that move
// it so: in an additive track called `name`, or with `add` false the keys that set it; in a clip that comes round as it did,
// or on the main timeline.
export interface Baking { add?: boolean; clip?: boolean; name?: string }
export const bake = (id: string, property: string, how: Baking = {}): Edit => ({ do: 'bake', id: holder(id), property, ...how });

/* --- reading them --- */
export interface Track { ref: TrackRef; motion: SceneMotion; at: number }
// Every track of keys in the scene, layer by layer from the bottom, their bones after them, the camera's last.
export function tracksOf(s: ProjectScene): Track[] {
  const out: Track[] = [];
  const take = (id: string, motions: SceneMotion[]) =>
    motions.forEach((motion, at) => {
      if (motion.kind === 'keys') out.push({ ref: { id, property: motion.property, ...(motion.add === 'true' && motion.id ? { track: motion.id } : {}) }, motion, at });
    });
  const walk = (layers: SceneLayer[]) => {
    for (const l of layers) {
      take(l.id, l.motions);
      for (const b of l.bones ?? []) take(`${l.id}/${b.id}`, b.motions);
      if (l.layers) walk(l.layers);
    }
  };
  walk(s.layers);
  take('#camera', s.camera.motions);
  return out;
}
export const keyCount = (s: ProjectScene) => tracksOf(s).reduce((n, t) => n + (t.motion.keys?.length ?? 0), 0);
export const sameTrack = (a: TrackRef, b: TrackRef) => holder(a.id) === holder(b.id) && a.property === b.property && (a.track ?? '') === (b.track ?? '');
export const trackOf = (s: ProjectScene, t: TrackRef) => tracksOf(s).find(x => sameTrack(x.ref, t)) ?? null;

// What a track's keys run along: so many seconds (its own duration, its clip's length or the main timeline's), or
// an input from `low` to `high` (its own, or its clip's from 0 to 1).
export type Run = { seconds: number } | { input: string };
export function runOf(m: SceneMotion, s: Pick<ProjectScene, 'length' | 'clips'>): Run {
  if (m.by) return { input: m.by };
  if (m.clip) {
    const c = s.clips.find(x => x.id === m.clip);
    if (c?.by) return { input: c.by };
    return { seconds: +(c?.length ?? 1) };
  }
  if (m.duration && +m.duration > 0) return { seconds: +m.duration };
  return { seconds: s.length || 12 };
}
export const clipOf = (s: Pick<ProjectScene, 'clips'>, id: string): SceneClip | null => s.clips.find(c => c.id === id) ?? null;
// The keys of a track the native side takes as the same one: within a thousandth of a second.
export const KEY_APART = 0.001;
export const keyNear = (m: SceneMotion, at: number) => (m.keys ?? []).findIndex(k => Math.abs(+k.at - at) < KEY_APART);
