// Keys moved along the time together, whichever view of the timeline they are moved in: the dope sheet's keys (DopeSheet.tsx)
// and the range of the keys selected over the ruler (KeyRange.tsx), which both views draw as it goes, straight from here
// and from the scene as the drag began. Keys of several tracks, layers and clips go as one: no farther than keeps each
// in its run, the key that closes a loop staying at its end (loops.ts). The whole of a drag is one step to undo.
import type { ProjectScene } from '../types';
import { headNow, openNow } from './clipview';
import { keepSheet, playheadIn } from './keying';
import { closingAt } from './loops';
import { edit, liveEdits, scene, type Edit } from './scene';
import { isInput, lieOf, movedTo, passesIn, scaleLeast, scaleRoom, shiftRoom, timeOf, trackKey, tracksByKey, type Selection } from './sheet';
import { KEY_APART, keysMove, type KeysOf, type Track, type TrackRef } from './tracks';

// A track's keys that are moved: `at` as written, scaled about `pivot` (its own time) within `low` to `length`; `first`,
// where its first run begins on what the timeline shows. `has`: its keys' times as `rounded`.
interface Part { ref: TrackRef; at: number[]; has: ReadonlySet<number>; pivot: number; low: number; length: number; first: number }
export interface Moving {
  before: ProjectScene;                // the scene as it began, which what is drawn is reckoned from
  parts: Map<string, Part>;            // by track (sheet.ts trackKey)
  still: Map<string, number>;          // the keys selected that close their loops
  room: { low: number; high: number; least: number; most: number };
  by: number;
  times: number;
  guide: number | null;                // the moment of another key or the playhead that what is dragged landed on
}
// Times as the native side writes them, to a ten-thousandth of a second.
const rounded = (at: number) => Math.round(at * 1e4);
let moving: Moving | null = null;
const listeners = new Set<() => void>();
export const keysMoving = () => moving;
// Told at each step of a drag and when it is over, to draw.
export function onKeysMoving(f: () => void) {
  listeners.add(f);
  return () => { listeners.delete(f); };
}
const tell = () => listeners.forEach(f => f());

// What of a selection is moved: scaled about the playhead, or about `about`, a moment of what the timeline shows. Where
// keys that close loops are selected with others, they stay; alone, copies of them are taken away from there.
export function partsOf(sel: Selection, s: ProjectScene, about?: number): Pick<Moving, 'parts' | 'still' | 'room'> {
  const tracks = tracksByKey(s), open = openNow(s), parts = new Map<string, Part>(), still = new Map<string, number>(), head = headNow(s);
  const all: { key: string; t: Track; at: number[]; end: number | null }[] = [];
  let free = false;
  for (const [key, v] of sel) {
    const t = tracks.get(key);
    if (!t) continue;
    const end = closingAt(t, s);
    all.push({ key, t, at: v.at, end });
    free ||= v.at.some(a => end === null || Math.abs(a - end) >= KEY_APART);
  }
  for (const { key, t, at, end } of all) {
    const along = lieOf(t, s, open), mine = free && end !== null ? at.filter(a => Math.abs(a - end) >= KEY_APART) : at;
    if (mine.length < at.length) still.set(key, end!);
    if (!mine.length) continue;
    if (isInput(along)) {
      parts.set(key, { ref: t.ref, at: mine, has: new Set(mine.map(rounded)), pivot: 0, low: -Infinity, length: Infinity, first: 0 });
      continue;
    }
    const first = along.open ? 0 : passesIn(along, 0, Infinity, 1)[0]?.start ?? 0;
    const pivot = about !== undefined ? about - first : along.open ? head : playheadIn(t, s, head) ?? 0;
    parts.set(key, { ref: t.ref, at: mine, has: new Set(mine.map(rounded)), pivot, low: along.low ?? 0, length: along.length, first });
  }
  const list = [...parts.values()].filter(p => Number.isFinite(p.length)), [low, high] = shiftRoom(list);
  // About a moment before or after a track's run, no nearer to it than that run begins or ends.
  const least = Math.max(scaleLeast(list), ...list.map(p => (p.pivot < p.low ? (p.low - p.pivot) / (Math.min(...p.at) - p.pivot) : p.pivot > p.length ? (p.pivot - p.length) / (p.pivot - Math.max(...p.at)) : 0)));
  return { parts, still, room: { low, high, least: Math.min(1, least), most: scaleRoom(list) } };
}
// The edits that move them, as the native side does: those scaled, about each track's own pivot.
export function movingEdits(m: Pick<Moving, 'parts' | 'by' | 'times'>): Edit[] {
  const keys = (p: Part): KeysOf => ({ ...p.ref, at: p.at });
  if (m.times === 1) return [keysMove([...m.parts.values()].map(keys), { by: m.by })];
  const by = new Map<number, KeysOf[]>();
  for (const p of m.parts.values()) {
    const list = by.get(p.pivot);
    if (list) list.push(keys(p));
    else by.set(p.pivot, [keys(p)]);
  }
  return [...by].map(([pivot, list]) => keysMove(list, { scale: m.times, pivot, by: m.by }));
}
// Where a key is as far as they have been moved; null for one that is not.
export function movedAt(m: Moving, key: string, at: number): number | null {
  const p = m.parts.get(key);
  return p?.has.has(rounded(at)) ? movedTo(at, m.by, m.times, p.pivot, p.length, p.low) : null;
}

// Takes hold of the keys selected. `to` takes them somewhere, held back as the native side holds them; `end` lets go of
// them there, with what is selected going along; `cancel` puts them back.
export function moveSelected(sel: Selection, s: ProjectScene, about?: number) {
  const m: Moving = { before: s, ...partsOf(sel, s, about), by: 0, times: 1, guide: null };
  const live = liveEdits();
  let begun = false;
  return {
    moving: m,
    to(to: { by?: number; times?: number; guide?: number | null }) {
      m.by = Math.min(m.room.high, Math.max(m.room.low, to.by ?? 0));
      m.times = Math.min(m.room.most, Math.max(m.room.least, to.times ?? 1));
      m.guide = to.guide ?? null;
      moving = m;
      begun = true;
      if (m.parts.size) live.step(movingEdits(m));
      tell();
    },
    async end() {
      m.guide = null;
      if (begun && m.parts.size) {
        live.step(movingEdits(m));
        await live.end();
        settle(m);
      }
      if (moving === m) moving = null;
      tell();
    },
    cancel() {
      if (begun) live.cancel();
      if (moving === m) moving = null;
      tell();
    },
  };
}
const settle = (m: Moving) => {
  const after = scene();
  if (after) keepSheet(after, (ref, at) => movedAt(m, trackKey(ref), at) ?? at, 0.002);
};
// Moved at once: one step.
export async function shiftSelected(sel: Selection, s: ProjectScene, by: number) {
  const m: Moving = { before: s, ...partsOf(sel, s), by: 0, times: 1, guide: null };
  m.by = Math.min(m.room.high, Math.max(m.room.low, by));
  if (!m.parts.size || !m.by) return;
  if ((await edit(movingEdits(m))).ok) settle(m);
}
// Each track's keys selected moved so that the first of them is at the playhead, as far as keeps them in its run.
export async function alignSelected(sel: Selection, s: ProjectScene) {
  const all = partsOf(sel, s), tracks = tracksByKey(s), by = new Map<string, number>(), edits: Edit[] = [];
  for (const [key, p] of all.parts) {
    const head = playheadIn(tracks.get(key)!, s);
    if (head === null) continue;
    const [low, high] = shiftRoom([{ at: p.at, length: p.length, low: p.low }]), d = Math.min(high, Math.max(low, head - Math.min(...p.at)));
    if (Math.abs(d) < 1e-6) continue;
    by.set(key, d);
    edits.push(keysMove([{ ...p.ref, at: p.at }], { by: d }));
  }
  if (!edits.length || !(await edit(edits)).ok) return;
  const after = scene();
  if (after) keepSheet(after, (ref, at) => at + (all.parts.get(trackKey(ref))?.at.includes(at) ? by.get(trackKey(ref)) ?? 0 : 0), 0.002);
}

// The moments of the keys of these tracks that are not moved, on what the timeline shows between `from` and `to`, in
// order: what is dragged lands on them (snapping.ts).
export function otherKeys(s: ProjectScene, refs: TrackRef[], moved: ReadonlyMap<string, Part>, from: number, to: number): number[] {
  const tracks = tracksByKey(s), open = openNow(s), out = new Set<number>();
  for (const ref of refs) {
    const key = trackKey(ref), t = tracks.get(key), along = t && lieOf(t, s, open);
    if (!t || !along || isInput(along)) continue;
    const mine = moved.get(key)?.at ?? [], keys = (t.motion.keys ?? []).map(k => +k.at).filter(a => !mine.some(x => Math.abs(x - a) < KEY_APART));
    for (const p of keys.length ? passesIn(along, from, to) : []) for (const a of keys) out.add(+timeOf(p, a).toFixed(4));
  }
  return [...out].filter(t => t >= from && t <= to).sort((a, b) => a - b);
}
// The first and the last moment of the keys selected that are moved, each in its track's first run; null for fewer
// than two moments.
export function rangeOf(sel: Selection, s: ProjectScene): [number, number] | null {
  let low = Infinity, high = -Infinity;
  for (const p of partsOf(sel, s).parts.values()) {
    if (!Number.isFinite(p.length)) continue;
    for (const a of p.at) {
      low = Math.min(low, p.first + a);
      high = Math.max(high, p.first + a);
    }
  }
  return high - low >= KEY_APART ? [low, high] : null;
}
