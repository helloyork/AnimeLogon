// The effect browser's moving thumbnails as the native side draws them (app/src/host_effects.cpp): asked for in
// the order they are to come, each said to be there once it is drawn, then fetched as fx/<key>.jpg. The native side
// keeps them while the project is open; so does this, by key, which changes with the picture or the scene of one.
import { send } from '../native';

// `picture`: the name of the pixels the scene's "picture" is, empty for the picture the project was made from. `preset`: one
// of the author's own, whose pictures the scene's "worn-1" and on are.
export interface ThumbAsk { key: string; picture: string; preset?: string; document: string; from: number; step: number; frames: number }
export interface ThumbBatch {
  project: string;
  width: number;
  height: number;
  side: number;
  sprite?: { width: number; height: number; bytes: string };
  list: ThumbAsk[];
}

// By key: the frames drawn, or 0 when it could not be.
const made = new Map<string, number>();
let project = '';
const told = new Set<() => void>();
// When the list was last asked for, and when the first and the last of it came: for the tests and the log.
export const timing = { asked: 0, first: 0, last: 0, count: 0, of: 0 };

export function thumbMade(m: { key: string; ok: boolean; frames: number }) {
  made.set(m.key, m.ok ? m.frames : 0);
  if (pending.delete(m.key)) {
    const now = performance.now();
    if (!timing.count++) timing.first = now - timing.asked;
    timing.last = now - timing.asked;
  }
  told.forEach(f => f());
}
// The frames of a thumbnail drawn; 0 for one that could not be, undefined for one not drawn yet.
export const thumbOf = (key: string) => made.get(key);
export function listenThumbs(f: () => void) {
  told.add(f);
  return () => { told.delete(f); };
}
let version = 0;
listenThumbs(() => { version++; });
export const thumbsVersion = () => version;

const pending = new Set<string>();
// Asks for the thumbnails of `batch`, in its order, in place of any asked for before that are not drawn yet; those
// there are already are said to be there again at once.
export function askThumbs(batch: ThumbBatch) {
  if (batch.project !== project) {
    made.clear();
    project = batch.project;
  }
  pending.clear();
  batch.list.forEach(a => { if (!made.has(a.key)) pending.add(a.key); });
  Object.assign(timing, { asked: performance.now(), first: 0, last: 0, count: 0, of: pending.size });
  const { project: _, ...rest } = batch;
  send('effectThumbs', rest);
}
