// Loops that come round smoothly: a track of what goes round - the main timeline, a clip or a run of its own that loops -
// whose last key is at the end with the first one's value. While this is on, what is edited of such a track is kept so,
// and a track that gets its second key gets the one at the end as well; and where the first key is at the start, the
// curve goes through the end without a corner. The native side does it to every edit, whoever sends it (sceneedit.cpp
// LoopsKept); this says the same of keys as they are here, for what is drawn while something is dragged, and tells the
// two stretches it writes `handles` for from those the person shaped. Nothing here sends anything.
import { useSyncExternalStore } from 'react';
import type { ProjectScene, SceneMotion } from '../types';
import { alongOf, isInput, keysOfMotion, slope, type Key } from './sheet';
import type { Edit } from './scene';
import { clipSet, KEY_APART, keyRemove, sceneLength, tracksOf, type Track } from './tracks';

/* --- whether it is on --- */
let on = globalThis.localStorage?.getItem('editor.loop.smooth') !== 'off';
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const smoothLoops = () => on;
export function setSmoothLoops(to: boolean) {
  on = to;
  globalThis.localStorage?.setItem('editor.loop.smooth', to ? 'on' : 'off');
  listeners.forEach(f => f());
}
export const useSmoothLoops = () => useSyncExternalStore(listen, smoothLoops);

/* --- what goes round --- */
// How long a run is, and whether it rests before the next, at its first key's value.
export interface Loop { length: number; rests: boolean }
// None for a track that is played once, there and back, or along an input.
export function loopOf(t: Track, s: Parameters<typeof alongOf>[1]): Loop | null {
  const along = alongOf(t, s);
  if (isInput(along) || along.repeat === 'bounce' || (along.repeat === 'once' && along.gapMax <= 0)) return null;
  return { length: along.length, rests: along.gapMax > 0 };
}
const alike = (a: Key, b: Key) => a.v.length === b.v.length && a.v.every((v, i) => Math.abs(v - b.v[i]) < 1e-6);
const endsAt = (keys: Key[], loop: Loop) => keys.length > 1 && Math.abs(keys.at(-1)!.at - loop.length) <= KEY_APART;
export const isClosed = (keys: Key[], loop: Loop | null): boolean => !!loop && endsAt(keys, loop) && alike(keys[0], keys.at(-1)!);
// Whether the last key of a closed track and its first are one moment, the run coming round at once rather than resting
// or being held there.
export const meets = (keys: Key[], loop: Loop | null) => isClosed(keys, loop) && !loop!.rests && keys[0].at <= KEY_APART;
// Whether a curve left to itself goes through that moment: one of two keys alone lies flat.
export const goesThrough = (keys: Key[], loop: Loop | null) => meets(keys, loop) && keys.length > 2;

/* --- the curve at the end --- */
const THIRD = 1 / 3, round = (h: number[]) => h.map(n => +n.toFixed(5) || 0);
// The handles the first stretch (`out`) and the last (`in`) have where they are automatic, as sceneedit.cpp SeamOf has
// them; null where they are flat there.
function seamOf(keys: Key[], loop: Loop | null, autoOut: boolean, autoIn: boolean): { out?: number[]; in?: number[] } {
  const n = keys.length;
  if (!(autoOut || autoIn) || !goesThrough(keys, loop) || keys.some(k => k.v.length !== 1)) return {};
  const first = keys[1].at - keys[0].at, last = keys[n - 1].at - keys[n - 2].at;
  let through = 0;
  if (autoOut && autoIn) {
    // As the slope of a key that has the last one before it and the second after it.
    const at = { ...keys[0], at: 0 };
    through = slope([{ ...keys[n - 2], at: -last }, at, { ...keys[1], at: first }], 1, 0);
  } else {
    const h = (autoOut ? keys[n - 2] : keys[0]).handles;
    if (h) {
      const across = autoOut ? (1 - h[2]) * last : h[0] * first, rise = autoOut ? -h[3] : h[1];
      through = across > 1e-6 ? rise / across : 0;
    }
  }
  if (Math.abs(through) * Math.max(first, last) < 1e-9) return {};
  return {
    ...(autoOut ? { out: round([THIRD, (through * first) / 3, 2 * THIRD, (-slope(keys, 1, 0) * first) / 3]) } : {}),
    ...(autoIn ? { in: round([THIRD, (slope(keys, n - 2, 0) * last) / 3, 2 * THIRD, (-through * last) / 3]) } : {}),
  };
}
const same = (a: number[] | undefined, b: number[] | undefined) => !!a && !!b && a.every((n, i) => Math.abs(n - b[i]) < 1.5e-5);
const automatic = ({ handles: _, ...k }: Key): Key => ({ ...k, ease: 'auto', bezier: [] });
const shaped = (k: Key, handles: number[]): Key => ({ ...k, ease: 'bezier', bezier: [], handles });
const put = (keys: Key[], out: Key | null, into: Key | null) => keys.map((k, i) => (out && i === 0 ? out : into && i === keys.length - 2 ? into : k));

// Keys as written, with the stretches that were written so automatic again: what edits are reckoned from.
export function opened(keys: Key[], loop: Loop | null): Key[] {
  const n = keys.length, out = keys[0]?.handles, into = keys[n - 2]?.handles;
  if (n < 3 || !(out || into) || !goesThrough(keys, loop)) return keys;
  const both = seamOf(keys, loop, true, true);
  if (same(out, both.out) && same(into, both.in)) return put(keys, automatic(keys[0]), automatic(keys[n - 2]));
  if (same(out, seamOf(keys, loop, true, false).out)) return put(keys, automatic(keys[0]), null);
  if (same(into, seamOf(keys, loop, false, true).in)) return put(keys, null, automatic(keys[n - 2]));
  return keys;
}
// And the other way round: the curve as it is drawn.
export function seamed(keys: Key[], loop: Loop | null): Key[] {
  const n = keys.length;
  if (n < 3 || !goesThrough(keys, loop)) return keys;
  const seam = seamOf(keys, loop, keys[0].ease === 'auto', keys[n - 2].ease === 'auto');
  return seam.out || seam.in ? put(keys, seam.out ? shaped(keys[0], seam.out) : null, seam.in ? shaped(keys[n - 2], seam.in) : null) : keys;
}

/* --- what an edit comes to --- */
// The keys an edit makes of `before` (as the gesture found them), the last one kept to the first or the first to the
// last, and one at the end where it was moved away or the track had none to come round to (sceneedit.cpp LoopsKept).
export function kept(before: Key[], after: Key[], loop: Loop | null): Key[] {
  if (!loop || after.length < 2 || isClosed(after, loop)) return after;
  const closed = isClosed(before, loop), end = () => [...after, { at: loop.length, v: [...after[0].v], ease: 'auto', bezier: [] }];
  if (!endsAt(after, loop)) {
    const alone = closed && after.length + 1 === before.length && after.every((k, i) => k.at === before[i].at && alike(k, before[i]));
    return (closed && !alone) || (before.length < 2 && !alike(after[0], after.at(-1)!)) ? end() : after;
  }
  if (!closed) return after;
  const back = !alike(after.at(-1)!, before.at(-1)!) && alike(after[0], before[0]);
  return back ? after.map((k, i) => (i ? k : { ...k, v: [...after.at(-1)!.v] })) : after.map((k, i) => (i < after.length - 1 ? k : { ...k, v: [...after[0].v] }));
}

/* --- a track's --- */
// A track's keys as edits are reckoned from, while loops are kept smooth; as written otherwise.
export function plainKeys(t: Track, s: ProjectScene): Key[] {
  // Worked out once while nothing of it changes: what is dragged is drawn from the same scene over and over.
  const was = worked.get(t.motion);
  if (was && was.s === s && was.on === on) return was.keys;
  const written = keysOfMotion(t.motion, s), keys = on && written.some(k => k.handles) ? opened(written, loopOf(t, s)) : written;
  worked.set(t.motion, { s, on, keys });
  return keys;
}
const worked = new WeakMap<SceneMotion, { s: ProjectScene; on: boolean; keys: Key[] }>();
// The time of the key that closes a track, which stays at the end while others are moved; null where none does or loops
// are not kept.
export function closingAt(t: Track, s: ProjectScene): number | null {
  const keys = on ? plainKeys(t, s) : [], loop = keys.length > 1 ? loopOf(t, s) : null;
  return isClosed(keys, loop) ? keys.at(-1)!.at : null;
}
// The length of a clip, or of the main timeline with none, changed. Where the keys are not spread over it, those that
// close loops are past the end once it is shorter: they go, and the loops are closed at the new one.
export function lengthSet(s: ProjectScene, clip: string | null, length: number, spread: boolean): Edit[] {
  const past = spread ? [] : tracksOf(s).flatMap(t => {
    const end = (clip ? t.motion.clip === clip : !t.motion.clip && !t.motion.duration && !t.motion.by) ? closingAt(t, s) : null;
    return end !== null && end > length + 1e-6 ? [keyRemove(t.ref, [end])] : [];
  });
  return [...past, clip ? clipSet(clip, { length }, spread) : sceneLength(length, spread)];
}
