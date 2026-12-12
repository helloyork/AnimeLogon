// What keys dragged on the timeline land on: the frames the project's timeline goes by, the playhead and the other keys
// that show, as they are chosen in its line (Timeline.tsx); all of it is off while Ctrl is held, or by its switch. Kept
// on this computer. The dope sheet, the curves and the range over the ruler land on the same.
import { useSyncExternalStore } from 'react';
import { headNow, openNow, snapHead } from './clipview';
import { landed } from './sheet';

export interface Snapping { on: boolean; frames: boolean; head: boolean; keys: boolean }
const KEPT = 'editor.snapping';
function read(): Snapping {
  const all = { on: true, frames: true, head: true, keys: true };
  try {
    const was = JSON.parse(globalThis.localStorage?.getItem(KEPT) ?? '{}');
    for (const k of Object.keys(all) as (keyof Snapping)[]) if (typeof was?.[k] === 'boolean') all[k] = was[k];
  } catch { /* as it is at first */ }
  return all;
}
let state = read();
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const snapping = () => state;
export function setSnapping(change: Partial<Snapping>) {
  state = { ...state, ...change };
  globalThis.localStorage?.setItem(KEPT, JSON.stringify(state));
  listeners.forEach(f => f());
}
export const useSnapping = () => useSyncExternalStore(listen, snapping);

// How near, in pixels, a key or the playhead takes what is dragged to it, before the frames do.
export const REACH = 6;
// Where what is dragged to the moment `t` of what the timeline shows lands, `pixels` wide a second (or an input's 1) and
// with the other keys' moments `keys`, in order; `free` while Ctrl is held. `on` is the key or the playhead it landed
// on, for a line there.
export function snapAt(t: number, pixels: number, keys: readonly number[], free: boolean): { t: number; on: number | null } {
  if (free || !state.on) return { t, on: null };
  const head = state.head ? headNow() : null, marks = state.keys ? keys : [];
  const key = landed(t, REACH / pixels, marks), at = head !== null ? landed(t, REACH / pixels, [head]) : key;
  const best = at.on !== null && (key.on === null || Math.abs(at.t - t) <= Math.abs(key.t - t)) ? at : key;
  return best.on !== null ? best : { t: state.frames ? snapHead(t) : within(t), on: null };
}
// A moment pointed at, where no keys are to land on: a frame, unless those are off.
export const snapFrame = (t: number, free: boolean) => (free || !state.on || !state.frames ? within(t) : snapHead(t));
// Not before what shows begins, nor past a clip's end.
function within(t: number) {
  const o = openNow();
  return o ? Math.min(o.high, Math.max(o.low, t)) : Math.max(0, t);
}
