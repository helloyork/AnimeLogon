// What a value of the project's picture is bound to, if anything: key frames, the sound playing, data such as
// the time of day, a wave over time, or a setting left to whoever uses the theme. Read from the motions that move
// it and from what is written for it, as the scene format has them (a `<keys>` or `<drive>` sets it, any number of
// `<wave>` and `<wander>` add on top, and `$id` makes it a setting). Keys along an input (`<keys by>`) are what a drive
// is, by a curve rather than in a straight line. Nothing here edits; scenefields.tsx does.
import type { SceneMotion } from '../types';

export type Binding = 'none' | 'keys' | 'sound' | 'data' | 'wave' | 'user';

// The sound's measures a value can follow, as the format names them.
export const SOUND_INPUTS = ['audio.level', 'audio.bass', 'audio.mid', 'audio.treble'];
export const isSound = (by: string | undefined) => !!by && SOUND_INPUTS.includes(by);

// The data a value can follow: the catalogue's numbers, less the sound's (a binding of its own) and the time since
// the scene started (which is what key frames and waves are for).
export const dataInputs = (data: { name: string; words: string[] }[]) =>
  data.filter(d => !d.words.length && d.name !== 'time' && !isSound(d.name)).map(d => d.name);

// Whether a motion takes a value from an input (the sound, data, a setting) and not from the time.
export const followsInput = (m: SceneMotion) => m.kind === 'drive' || (m.kind === 'keys' && !!m.by);

// What the value is bound to. `motions` are those that move it; `setting` whether it is written as a setting. What
// follows a setting ("$id") is that setting's too, over a range of its own. An additive track is laid over the value, whatever
// that is bound to, and binds nothing (AddedTracks.tsx).
export function bindingOf(motions: SceneMotion[], setting: boolean): Binding {
  if (setting) return 'user';
  motions = motions.filter(m => m.add !== 'true');
  const sets = motions.find(m => m.kind === 'drive' || m.kind === 'keys');
  if (sets && !followsInput(sets)) return 'keys';
  if (sets) return isSound(sets.by) ? 'sound' : sets.by?.startsWith('$') ? 'user' : 'data';
  return motions.length ? 'wave' : 'none';
}

// Whether nothing of the value itself is left to set while it is bound so: key frames, a drive and a setting each
// say what it is; a wave only moves it about what it is.
export const takesWhole = (b: Binding) => b === 'keys' || b === 'sound' || b === 'data' || b === 'user';

// Whether a value written for something differs from what it is when not written. Numbers are compared as
// numbers ("1" and "1.0" are one value), anything else as written; a setting is never a change of the value.
export function changedFrom(written: string | undefined, unwritten: string): boolean {
  if (written === undefined || written.startsWith('$')) return false;
  const a = Number(written), b = Number(unwritten);
  if (written.trim() !== '' && unwritten.trim() !== '' && Number.isFinite(a) && Number.isFinite(b)) return Math.abs(a - b) > 1e-9;
  return written !== unwritten;
}
