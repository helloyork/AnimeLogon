// What the timeline and the properties panel share about key frames, kept outside React as the stage's clock is
// (stageclock.ts): whether edits at the playhead write keys (automatic keying), the keys selected on the dope sheet
// and the tracks picked there, which additive tracks are played alone and which of a value's tracks takes what is done on the
// stage, what was copied, and the playhead's moment in a track's own time. Adding keys at the playhead (the K key, a
// property's key mark) and taking them away go through here.
import { useEffect, useReducer, useSyncExternalStore } from 'react';
import { t as tr, tn } from '../i18n';
import { send } from '../native';
import { toast } from '../store';
import type { Project, ProjectScene } from '../types';
import { headNow, inputHeld, inputReal, openNow, useClipView } from './clipview';
import { aligned, cornered, cutAt, shapeText } from './curves';
import { inputHeldHere } from './heldinput';
import { isClosed, loopOf, opened, plainKeys, seamed } from './loops';
import { trackLabel, trackName } from './keyframes';
import { addedTo, alongOf, copyKeys, isInput, keepSelection, keysOfMotion, lanesOf, lieOf, localAt, mainRun, mutedTrack, pasted, resultAt, trackKey, tracksByKey, valueAlong, valueAt, weightAt, type Copied, type Heard, type Selection } from './sheet';
import { edit, scene, type Edit } from './scene';
import { askStage, stageTime, useStageClock } from './stageclock';
import { writtenValue } from './trackvalue';
import { keyNear, keyRemove, keySet, trackAdd, trackClip, trackOf, type Ease, type Track, type TrackRef } from './tracks';

/* --- a small store --- */
interface Keying {
  auto: boolean;         // edits at the playhead write keys
  selected: Selection;   // keys selected on the dope sheet
  picked: string[];      // tracks picked by their names (sheet.ts trackKey)
  solo: ReadonlySet<string>;            // additive tracks the stage plays alone, by their ids
  targets: ReadonlyMap<string, string>; // by value, the additive track that takes what is done on the stage
  added: { track: string } | null;      // the additive track made last, which the panel and the timeline bring into view
}
let state: Keying = { auto: false, selected: new Map(), picked: [], solo: new Set(), targets: new Map(), added: null };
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
// Picking one track of a value, and no other of it, has it take what is done on the stage from then on.
export const selectSheet = (selected: Selection, picked: string[] = []) => set({ selected, picked, ...(picked.length ? { targets: aimed(picked) } : {}) });
function aimed(picked: string[]): ReadonlyMap<string, string> {
  const of = new Map<string, Set<string>>();
  for (const key of picked) {
    const cut = key.lastIndexOf('|'), value = key.slice(0, cut);
    of.set(value, (of.get(value) ?? new Set()).add(key.slice(cut + 1)));
  }
  const out = new Map(state.targets);
  for (const [value, tracks] of of) {
    const [only] = tracks;
    if (tracks.size > 1) continue;
    if (only) out.set(value, only);
    else out.delete(value);
  }
  return out;
}
// What is selected of keys that are no longer there is let go of; the rest follow where `moved` says they went.
export function keepSheet(s: ProjectScene, moved?: Parameters<typeof keepSelection>[2], near?: number) {
  const kept = keepSelection(state.selected, s, moved, near);
  const tracks = new Set([...kept.keys()]);
  const lanes = state.picked.length ? new Set(lanesOf(s).map(l => trackKey(l.ref))) : null, picked = state.picked.filter(k => lanes!.has(k));
  if (kept.size !== state.selected.size || [...state.selected].some(([k, v]) => !tracks.has(k) || kept.get(k)!.at.join() !== v.at.join()) || picked.length !== state.picked.length)
    set({ selected: kept, picked });
}
// What was selected at each of the project's moments when it was left for another: undo and redo, which come back to one,
// select that again.
const then = new Map<number, Pick<Keying, 'selected' | 'picked'>>();
// Told as the project goes from `was` to `now`.
export function keysAt(was: Project | null, now: Project | null) {
  if (was?.id !== now?.id) then.clear();
  if (!was || !now || was.id !== now.id || was.moment === now.moment) return;
  const known = then.get(now.moment);
  then.delete(was.moment);
  then.set(was.moment, { selected: state.selected, picked: state.picked });
  if (then.size > 256) then.delete(then.keys().next().value!);
  if (!known?.selected.size || !was.scene || !now.scene) return;
  // Only where the step was about them: after any other, what is selected stays.
  const old = tracksByKey(was.scene), made = tracksByKey(now.scene), keysOf = (t: Track | undefined) => JSON.stringify(t?.motion.keys ?? null);
  if ([...known.selected.keys()].every(k => keysOf(old.get(k)) === keysOf(made.get(k)))) return;
  const selected = keepSelection(known.selected, now.scene), lanes = new Set(lanesOf(now.scene).map(l => trackKey(l.ref)));
  if (selected.size) set({ selected, picked: known.picked.filter(k => lanes.has(k)) });
}
const trackOfKey = (s: ProjectScene, key: string) => tracksByKey(s).get(key);

/* --- additive tracks --- */
// Which of a value's tracks takes what is done on the stage, where bones are posed and with K there: the one that sets the
// value, or the additive one picked last, until another is. The panel and the timeline need none: each track there has its
// own number and its own keys. While one of the value's is played alone, that one does, as no other shows.
const valueKey = (t: TrackRef) => `${t.id === '' ? '#camera' : t.id}|${t.property}`;
export function targetOf(ref: TrackRef, s: ProjectScene): Track | null {
  const all = addedTo(s, ref.id, ref.property).map(m => m.id!);
  if (!all.length) return null;
  const wanted = state.targets.get(valueKey(ref)), alone = all.filter(id => state.solo.has(id));
  const id = alone.length ? (alone.includes(wanted ?? '') ? wanted : alone[0]) : all.find(x => x === wanted);
  return id ? trackOf(s, { id: ref.id, property: ref.property, track: id }) : null;
}
export function setTarget(ref: TrackRef) {
  const targets = new Map(state.targets);
  if (ref.track) targets.set(valueKey(ref), ref.track);
  else targets.delete(valueKey(ref));
  set({ targets });
}
// Whether `ref`, one of a value's tracks, is the one; false where the value has no additive ones to tell apart.
export function isTarget(ref: TrackRef, s: ProjectScene): boolean {
  return addedTo(s, ref.id, ref.property).length > 0 && (targetOf(ref, s)?.ref.track ?? '') === (ref.track ?? '');
}
function play(solo: ReadonlySet<string>) {
  set({ solo });
  send('projectSolo', { tracks: [...solo] });
  askStage();
}
// Played alone on the stage, the value is what is written for it and this track: the others, what sets it and its waves
// are left out. Only here, while the project is open: it is no part of it.
export function setSolo(tracks: string[], on: boolean) {
  const solo = new Set(state.solo);
  for (const track of tracks) {
    if (on) solo.add(track);
    else solo.delete(track);
  }
  play(solo);
}
// What a value comes to now: with whom it is heard, and what its inputs are.
export const heardNow = (s: ProjectScene): Heard => ({ solo: state.solo, inputs: by => inputHeldHere(by) ?? inputHeld(by, s) ?? inputReal(by, s) });
export const totalNow = (ref: TrackRef, s: ProjectScene, writtenAs: string, time = stageTime(), plain = false): number | null =>
  resultAt(s, ref.id, ref.property, time, writtenAs, { ...heardNow(s), plain })?.[0] ?? null;
// The weight an additive track has now, or why what is done on the stage cannot go into it.
export function weightNow(t: Track, s: ProjectScene, time = stageTime()): number | 'muted' | 'weight' {
  if (mutedTrack(s, t.ref.track) && !state.solo.has(t.ref.track!)) return 'muted';
  const w = weightAt(s, t.ref.id, t.motion, time, heardNow(s)) ?? 0;
  return w > 0.001 ? w : 'weight';
}
export const sayRefused = (t: TrackRef, why: 'muted' | 'weight') => toast(tr(`track.refused.${why}`, { name: trackName(t.id, t.track!) }));
// A new additive track of a value, with a key at the playhead that adds nothing yet, in the clip open if there is one: what
// is done on the stage goes into it, and its rows come into view (AddedTracks.tsx, Timeline.tsx). `close` puts away what it
// was chosen in, which would cover them.
export async function addAdditive(id: string, property: string, close?: () => void) {
  const s = scene(), open = s && openNow(s);
  if (!s) return;
  const a = await edit([trackAdd(id, property, { ...(open ? { clip: open.clip } : {}), keys: [{ at: playheadIn(null, s) ?? 0, value: 0, ease: 'auto' }] })]);
  if (!a.ok || !a.made[0]) return;
  close?.();
  const track = trackKey({ id, property, track: a.made[0] });
  selectSheet(new Map(), [track]);
  set({ added: { track } });
}
// Of a track that is gone nothing is played alone any more; of another project (`all`) nothing is kept. Which track takes
// what is done on the stage is kept, for one that undo and redo take away and bring back.
export function keepTracks(s: ProjectScene | null, all = false) {
  if (all || !s) {
    if (state.solo.size) play(new Set());
    if (state.targets.size || state.selected.size || state.picked.length) set({ targets: new Map(), selected: new Map(), picked: [] });
    return;
  }
  if (!state.solo.size) return;
  const ids = new Set([...tracksByKey(s).values()].map(t => t.ref.track));
  if ([...state.solo].some(id => !ids.has(id))) play(new Set([...state.solo].filter(id => ids.has(id))));
}

/* --- the playhead in a track's own time --- */
// Where the playhead is in the time of the track, or, where it has none yet, of what the timeline shows, where a new one
// goes; null for keys in a clip that follows an input, unless one that follows it is open, whose playhead that is, and for
// those that follow one by themselves, which are a curve of what the value is bound to (ResponseCurve.tsx) and no key
// frames. The end of the main timeline is its own end, not its start again.
export function playheadIn(t: Track | null, s: ProjectScene, time = stageTime()): number | null {
  if (!t && openNow(s)) return headNow(s);
  if (t?.motion.by) return null;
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
// the dope sheet shows. Of those picked, one whose value follows an input takes none, which is said where none does.
// The moment of the next key frame before the playhead or after it (`way` -1 or 1), among those of the tracks K adds to: the
// ones picked, else those with keys selected, else all that show. Null where there is none.
export function keyBeside(way: -1 | 1): number | null {
  const { picked, selected } = state, s = scene();
  const refs = picked.length ? shown.filter(r => picked.includes(trackKey(r))) : selected.size ? [...selected.values()].map(v => v.ref) : shown;
  let by = Infinity;
  for (const ref of s ? refs : []) {
    const t = trackOf(s!, ref), at = t && playheadIn(t, s!);
    if (!t || at === null) continue;
    for (const k of t.motion.keys ?? []) {
      const far = (+k.at - at) * way;
      if (far > 1e-3 && far < by) by = far;
    }
  }
  return by === Infinity ? null : headNow(s) + by * way;
}
export function keyTracks() {
  const { picked, selected } = state, s = scene();
  const refs = picked.length ? shown.filter(r => picked.includes(trackKey(r))) : selected.size ? [...selected.values()].map(v => v.ref) : shown;
  // A value that only has additive tracks gets its first key where it is picked itself.
  const first = s && picked.length ? lanesOf(s).filter(l => !l.track && !l.under && picked.includes(trackKey(l.ref)) && addedTo(s, l.ref.id, l.ref.property).length && !l.autos.some(a => a.kind === 'drive' || a.kind === 'keys' || a.kind === 'sway')) : [];
  const edits = [...keysHere(refs, s), ...first.flatMap(l => {
    const value = writtenValue(l.ref, s!);
    return value === null ? [] : firstKey(l.ref, s!, value);
  })];
  if (edits.length) void edit(edits);
  const bound = s && !edits.length && picked.length ? lanesOf(s).find(l => picked.includes(trackKey(l.ref)) && l.autos.some(a => a.kind === 'drive' || a.kind === 'keys')) : null;
  if (bound) toast(tr('keys.bound', { name: trackLabel(bound.ref, s) }));
  return edits.length > 0;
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
// Whether a track that goes round comes to its end as it began (loops.ts) and goes on from there without a corner.
function comesRound(t: Track, s: ProjectScene): boolean {
  const loop = loopOf(t, s), keys = seamed(opened(keysOfMotion(t.motion, s), loop), loop);
  return isClosed(keys, loop) && !cornered(keys, loop);
}
const roundOf = (refs: TrackRef[], s: ProjectScene) => refs.map(r => trackOf(s, r)).filter((t): t is Track => !!t && !!loopOf(t, s));
// Whether every one of these that goes round does; null where none goes round.
export function loopsClosed(refs: TrackRef[], s: ProjectScene): boolean | null {
  const round = roundOf(refs, s);
  return round.length ? round.every(t => comesRound(t, s)) : null;
}
// Whether one of these with keys enough to come round does not, though loops are kept smooth.
export const loopsBroken = (refs: TrackRef[], s: ProjectScene) => roundOf(refs, s).some(t => (t.motion.keys?.length ?? 0) > 1 && !comesRound(t, s));
// Closes them, with a smooth curve through the end, or opens them again: one step.
export function closeLoops(refs: TrackRef[], on: boolean) {
  const s = scene(), edits: Edit[] = [];
  if (!s) return;
  for (const ref of refs) {
    const t = trackOf(s, ref), loop = t && loopOf(t, s);
    if (!t || !loop) continue;
    const written = keysOfMotion(t.motion, s), keys = opened(written, loop), closed = isClosed(keys, loop), last = keys.at(-1)!;
    if (on && closed) {
      // Only a corner is left to take away: handles set by hand are turned onto one line, other curves run on by themselves.
      const shown = seamed(keys, loop), ends = [shown[0], shown.at(-2)!];
      if (!cornered(shown, loop)) continue;
      if (ends.every(k => k.ease === 'bezier')) edits.push(...aligned(shown, 0, 0, loop).map(({ i, ...shape }) => keySet(ref, { at: shown[i].at, ease: 'bezier', ...shapeText(shape) })));
      else edits.push(...ends.filter(k => k.ease !== 'bezier' && k.ease !== 'auto').map(k => keySet(ref, { at: k.at, ease: 'auto' })));
      continue;
    }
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
// `onto`: the additive tracks that take it, with the weight each has now.
export function keyedAt(): { at?: number; along?: { by: string; at: number }; onto?: { id: string; property: string; track: string; weight: number }[] } {
  const s = scene(), onto = s ? placedInto(s).map(({ t, weight }) => ({ id: t.ref.id, property: t.ref.property, track: t.ref.track!, weight: typeof weight === 'number' ? +weight.toFixed(6) : 0 })) : [];
  const into = onto.length ? { onto } : {};
  if (!state.auto) return into;
  const open = openNow();
  return { at: +stageTime().toFixed(6), ...(open?.input ? { along: { by: open.input, at: headNow() } } : {}), ...into };
}
const PLACING = ['x', 'y', 'width', 'height', 'rotation'];
// The additive tracks of layers' places, sizes and angles that take what is done on the stage.
function placedInto(s: ProjectScene) {
  const values = new Set([...state.targets.keys(), ...(state.solo.size ? lanesOf(s).filter(l => state.solo.has(l.ref.track ?? '')).map(l => valueKey(l.ref)) : [])]);
  return [...values].flatMap(value => {
    const [id, property] = value.split('|'), t = PLACING.includes(property) && !id.includes('/') && id !== '#camera' ? targetOf({ id, property }, s) : null;
    return t ? [{ t, weight: weightNow(t, s) }] : [];
  });
}
// Whether a drag that changes these values of these layers may be begun: not where one would go into a track that is muted
// or weighs nothing, which is said.
export function mayPlace(ids: string[], properties: string[]): boolean {
  const s = scene(), bad = s && placedInto(s).find(({ t, weight }) => typeof weight !== 'number' && ids.includes(t.ref.id) && properties.includes(t.ref.property));
  if (bad) sayRefused(bad.t.ref, bad.weight as 'muted' | 'weight');
  return !bad;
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
  // An additive track that is not there, on another layer or since it was deleted, is made anew.
  const again: { key: string; ref: TrackRef; at: number[] }[] = [];
  for (const v of want.values()) {
    const mine = keys.filter(k => trackKey(k.ref) === trackKey(v.ref)), made = open && !trackOf(s, v.ref);
    if (v.ref.track && !trackOf(s, v.ref)) {
      const name = s.tracks?.[v.ref.track]?.name;
      edits.push(trackAdd(v.ref.id, v.ref.property, { ...(open ? { clip: open.clip } : {}), ...(name ? { name } : {}), keys: mine.map(k => k.key) }));
      again.push({ key: trackKey(v.ref), ref: v.ref, at: v.at });
      continue;
    }
    if (made) edits.push(keySet(v.ref, { ...mine[0].key, at: 0 }), trackClip(v.ref, open.clip));
    edits.push(...mine.map(k => keySet(k.ref, k.key)));
    if (made && !v.at.some(a => a < 0.001)) edits.push(keyRemove(v.ref, [0]));
  }
  void edit(edits, { step: tn('step.keys_add', keys.length) }).then(a => {
    const now = scene();
    again.forEach((x, n) => {
      const ref = { ...x.ref, track: a.made[n] };
      want.delete(x.key);
      if (ref.track) want.set(trackKey(ref), { ref, at: x.at });
    });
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
