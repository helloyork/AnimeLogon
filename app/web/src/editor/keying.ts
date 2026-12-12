// What the timeline and the properties panel share about key frames, kept outside React as the stage's clock is
// (stageclock.ts): whether edits at the playhead write keys (automatic keying), the keys selected on the dope sheet
// and the tracks picked there, what was copied, and the playhead's moment in a track's own time. Adding keys at the
// playhead (the K key, a property's key mark) and taking them away go through here.
import { useEffect, useReducer, useSyncExternalStore } from 'react';
import { t as tr, tn } from '../i18n';
import { toast } from '../store';
import type { ProjectScene } from '../types';
import { headNow, inputHeld, inputReal, openNow, useClipView } from './clipview';
import { cutAt } from './curves';
import { isClosed, loopOf, opened, plainKeys } from './loops';
import { alongOf, copyKeys, isInput, keepSelection, keysOfMotion, lanesOf, lieOf, localAt, mainRun, pasted, trackKey, tracksByKey, valueAlong, valueAt, type Copied, type Selection } from './sheet';
import { edit, scene, type Edit } from './scene';
import { stageTime, useStageClock } from './stageclock';
import { keyNear, keyRemove, keySet, trackClip, trackOf, type Ease, type Track, type TrackRef } from './tracks';

/* --- a small store --- */
interface Keying {
  auto: boolean;         // edits at the playhead write keys
  selected: Selection;   // keys selected on the dope sheet
  picked: string[];      // tracks picked by their names (sheet.ts trackKey)
}
let state: Keying = { auto: false, selected: new Map(), picked: [] };
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
function set(change: Partial<Keying>) {
  state = { ...state, ...change };
  listeners.forEach(f => f());
}
export const keying = () => state;
export const useKeying = () => useSyncExternalStore(listen, keying);
export const setAutoKey = (on: boolean) => set({ auto: on });
export const selectSheet = (selected: Selection, picked: string[] = []) => set({ selected, picked });
// What is selected of keys that are no longer there is let go of; the rest follow where `moved` says they went.
export function keepSheet(s: ProjectScene, moved?: Parameters<typeof keepSelection>[2], near?: number) {
  const kept = keepSelection(state.selected, s, moved, near);
  const tracks = new Set([...kept.keys()]);
  const lanes = state.picked.length ? new Set(lanesOf(s).map(l => trackKey(l.ref))) : null, picked = state.picked.filter(k => lanes!.has(k));
  if (kept.size !== state.selected.size || [...state.selected].some(([k, v]) => !tracks.has(k) || kept.get(k)!.at.join() !== v.at.join()) || picked.length !== state.picked.length)
    set({ selected: kept, picked });
}
const trackOfKey = (s: ProjectScene, key: string) => tracksByKey(s).get(key);

/* --- the playhead in a track's own time --- */
// Where the playhead is in the time of the track, or, where it has none yet, of what the timeline shows, where a new one
// goes; null for keys along an input, unless a clip that follows it is open, whose playhead that is. The end of the main
// timeline is its own end, not its start again.
export function playheadIn(t: Track | null, s: ProjectScene, time = stageTime()): number | null {
  if (!t && openNow(s)) return headNow(s);
  const along = t ? alongOf(t, s) : mainRun(s.length);
  if (isInput(along)) return inputHeld(along.input, s);
  const at = along.main && time <= along.length + 1e-9 ? time : localAt(along, time);
  return +at.toFixed(4);
}

// A track's value where the playhead is in it, written as its keys are.
export function valueNow(t: Track, s: ProjectScene, time = stageTime()): string {
  const along = alongOf(t, s), held = isInput(along) ? inputHeld(along.input, s) ?? inputReal(along.input, s) : null;
  return held === null ? valueAt(t, s, time) : valueAlong(t, s, held);
}

/* --- keys added and taken away --- */
// How a key put at `at` of a track goes on to the next: automatically; but in a stretch shaped by handles (curves.ts)
// nothing is said of it, and the native side cuts the stretch in two there, so that the curve keeps its shape.
export const newEase = (t: Track, s: ProjectScene, at: number): { ease?: Ease } => (cutAt(plainKeys(t, s), at) >= 0 ? {} : { ease: 'auto' });
// The tracks the dope sheet shows (DopeSheet.tsx), for K where the focus is not on it.
let shown: TrackRef[] = [];
export const setShownTracks = (refs: TrackRef[]) => { shown = refs; };
// What is done to whole tracks is done to: those picked by their names or their blocks, else those with keys selected.
export function tracksActedOn(s: ProjectScene): TrackRef[] {
  const { picked, selected } = state;
  return picked.length ? picked.map(k => trackOfKey(s, k)?.ref).filter((r): r is TrackRef => !!r) : [...selected.values()].map(v => v.ref);
}
// K: keys at the playhead on the tracks picked by their names, else on those with keys selected, else on every track
// the dope sheet shows.
export function keyTracks() {
  const { picked, selected } = state;
  const refs = picked.length ? shown.filter(r => picked.includes(trackKey(r))) : selected.size ? [...selected.values()].map(v => v.ref) : shown;
  return addKeysHere(refs);
}

// The keys at the playhead of these tracks, as they are there now: one undo step.
export function keysHere(refs: TrackRef[], s: ProjectScene | null = scene()): Edit[] {
  const out: Edit[] = [];
  if (!s) return out;
  for (const ref of refs) {
    const t = trackOf(s, ref), at = t && playheadIn(t, s);
    if (!t || at === null) continue;
    out.push(keySet(ref, { at, value: valueNow(t, s), ...(keyNear(t.motion, at) < 0 ? newEase(t, s, at) : {}) }));
  }
  return out;
}
export function addKeysHere(refs: TrackRef[]) {
  const edits = keysHere(refs);
  if (edits.length) void edit(edits);
  return edits.length > 0;
}
// A property's first key, at the playhead: on the main timeline, or in the clip open. A new track begins on the main
// timeline, which the moment may be past the end of, so it goes into the clip with a key at 0, which then goes.
export function firstKey(ref: TrackRef, s: ProjectScene, value: string | number): Edit[] {
  const at = playheadIn(null, s) ?? 0, open = openNow(s), key = (a: number) => keySet(ref, { at: a, value, ease: 'auto' });
  if (!open) return [key(at)];
  return [key(0), trackClip(ref, open.clip), ...(Math.abs(at) < 0.001 ? [] : [key(at), keyRemove(ref, [0])])];
}

/* --- loops --- */
// Whether every one of these tracks that goes round comes to its end as it began (loops.ts); null where none goes round.
export function loopsClosed(refs: TrackRef[], s: ProjectScene): boolean | null {
  const round = refs.map(r => trackOf(s, r)).filter((t): t is Track => !!t && !!loopOf(t, s));
  return round.length ? round.every(t => isClosed(keysOfMotion(t.motion, s), loopOf(t, s))) : null;
}
// Closes them, with a smooth curve through the end, or opens them again: one step.
export function closeLoops(refs: TrackRef[], on: boolean) {
  const s = scene(), edits: Edit[] = [];
  if (!s) return;
  for (const ref of refs) {
    const t = trackOf(s, ref), loop = t && loopOf(t, s);
    if (!t || !loop) continue;
    const written = keysOfMotion(t.motion, s), keys = opened(written, loop), closed = isClosed(keys, loop), last = keys.at(-1)!;
    if (closed === on) continue;
    if (!on) {
      edits.push(keyRemove(ref, [last.at]));
      continue;
    }
    const atEnd = keys.length > 1 && loop.length - last.at < 0.001, first = t.motion.keys![0];
    edits.push(keySet(ref, { at: atEnd ? last.at : loop.length, value: first.value, ease: 'auto' }));
    // The stretches on either side of the end run on by themselves, but for one that holds.
    const before = atEnd ? keys.at(-2)! : last;
    for (const k of before === keys[0] ? [keys[0]] : [keys[0], before]) if (k.ease !== 'step' && k.ease !== 'auto') edits.push(keySet(ref, { at: k.at, ease: 'auto' }));
  }
  if (edits.length) void edit(edits, { step: tr('timeline.smooth'), loops: true });
}
// A key at the playhead of `ref` with `value` (what the property is there now), or the one there taken away.
export function toggleKey(ref: TrackRef, value: string | number) {
  const s = scene();
  if (!s) return;
  const t = trackOf(s, ref), at = playheadIn(t, s);
  if (at === null) return;
  const here = t ? keyNear(t.motion, at) : -1;
  if (t && here >= 0) void edit([keyRemove(ref, [+t.motion.keys![here].at])]);
  else void edit(t ? [keySet(ref, { at, value, ...newEase(t, s, at) })] : firstKey(ref, s, value));
}
// A value set in the panel or on the stage for a property that has keys: a key at the playhead, where automatic keying
// is on or one is there already; null where it is neither, which is said once in a while.
let toldAt = 0;
export function keyedValue(ref: TrackRef, value: string | number): Edit[] | null {
  const s = scene(), t = s && trackOf(s, ref), at = t && s ? playheadIn(t, s) : null;
  if (!t || at === null) return null;
  const there = keyNear(t.motion, at) >= 0;
  if (state.auto || there) return [keySet(ref, { at, value, ...(there ? {} : newEase(t, s, at)) })];
  if (performance.now() - toldAt > 3000) {
    toldAt = performance.now();
    toast(tr('keys.not_here'));
  }
  return [];
}

// What a drag, a resize or a turn on the stage adds to say that with automatic keying on, a property set by keys is set
// at the playhead: the key there changes, or one is made there (sceneedit.cpp, scenedrag::Drag::at); along an input that
// is held while a clip that follows it is open, at that.
export function keyedAt(): { at?: number; along?: { by: string; at: number } } {
  if (!state.auto) return {};
  const open = openNow();
  return { at: +stageTime().toFixed(6), ...(open?.input ? { along: { by: open.input, at: headNow() } } : {}) };
}

/* --- copying --- */
let copied: Copied | null = null;
export function copySelected() {
  const s = scene();
  // What runs on by itself through a loop's end does so where it is pasted too.
  const c = s && copyKeys(state.selected, s, t => new Set(plainKeys(t, s).filter(k => k.ease === 'auto').map(k => k.at)));
  if (c) copied = c;
  return !!c;
}
export const hasCopied = () => !!copied;
// What was copied, from the playhead on, onto `onto` (the layer selected) where it all came from one other layer.
export function pasteHere(onto: string | null) {
  const s = scene();
  if (!s || !copied) return;
  const time = stageTime(), open = openNow(s);
  // Those that would fall past the end of their run are left out.
  const room = (ref: TrackRef) => {
    const t = trackOf(s, ref), along = t ? lieOf(t, s, openNow(s)) : open ? { length: open.high } : mainRun(s.length);
    return 'input' in along ? 0 : along.length;
  };
  const keys = pasted(copied, onto, ref => playheadIn(trackOf(s, ref), s, time)).filter(k => k.key.at <= room(k.ref) + 1e-6);
  if (!keys.length) return;
  // What was pasted is what is selected once it is there.
  const want: Selection = new Map();
  for (const k of keys) {
    const v = want.get(trackKey(k.ref)) ?? { ref: k.ref, at: [] };
    v.at.push(k.key.at);
    want.set(trackKey(k.ref), v);
  }
  // A track there was none of yet goes into the clip open, as its first key does (firstKey).
  const edits: Edit[] = [];
  for (const v of want.values()) {
    const mine = keys.filter(k => trackKey(k.ref) === trackKey(v.ref)), made = open && !trackOf(s, v.ref);
    if (made) edits.push(keySet(v.ref, { ...mine[0].key, at: 0 }), trackClip(v.ref, open.clip));
    edits.push(...mine.map(k => keySet(k.ref, k.key)));
    if (made && !v.at.some(a => a < 0.001)) edits.push(keyRemove(v.ref, [0]));
  }
  void edit(edits, { step: tn('step.keys_add', keys.length) }).then(a => {
    const now = scene();
    if (a.ok && now) selectSheet(keepSelection(want, now));
  });
}

// The playhead's moment, for what shows a value there: drawn again when the clock is taken somewhere, or the playhead
// of a clip open, and a few times a second while either plays (`on`: only while there is something that changes with it).
export function usePlayhead(on: boolean): number {
  const clock = useStageClock(), clip = useClipView();
  const [, tick] = useReducer((x: number) => x + 1, 0);
  useEffect(() => {
    if (!on || !(clock.playing || clip.sweep)) return;
    const timer = window.setInterval(tick, 150);
    return () => window.clearInterval(timer);
  }, [on, clock.playing, clip.sweep]);
  return stageTime();
}
