// The input whose curve is being worked on (ResponseCurve.tsx): what it was in the stage's newest frame, which each frame
// says when it is asked to (X-Scene-Input, app/src/host_stage.cpp), and what the author has put it at, for the stage to be
// drawn as if it were that. Kept outside React as the stage's clock is, since it changes with every frame. No more than one
// is watched, while its curve is open; then the stage has the real one again. Nothing of it is the project's.
import { useSyncExternalStore } from 'react';
import { askStage } from './stageclock';

// `now` is null until a frame has said, and where nothing is known of it: no battery, nothing playing.
export interface Watched { by: string; smoothing: number; held: number | null; now: number | null }
let state: Watched | null = null;
const listeners = new Set<() => void>();
export const onInput = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
const set = (next: Watched | null) => {
  state = next;
  listeners.forEach(f => f());
};
export const inputWatched = () => state;
export const useInputWatched = () => useSyncExternalStore(onInput, inputWatched);

// Along another input it is let go of; the same one followed more smoothly stays where it is held.
export function watchInput(by: string, smoothing: number) {
  if (state?.by === by && state.smoothing === smoothing) return;
  set(state?.by === by ? { ...state, smoothing } : { by, smoothing, held: null, now: null });
  askStage();
}
export function unwatchInput() {
  if (!state) return;
  set(null);
  askStage();
}
// Held at `at`, or let go of with null. The frames come by themselves while the stage plays; else one is asked for.
export function holdInput(at: number | null) {
  if (!state || state.held === at) return;
  set({ ...state, held: at });
  askStage();
}
// What `by` is held at here; null for another, or where it is not.
export const inputHeldHere = (by: string) => (state?.by === by ? state.held : null);

// What is added to what the stage's frames are asked for with; and what a frame said: the input's name and number, or "-".
export const inputAsks = () => (state ? `&say=${encodeURIComponent(state.by)}:${state.smoothing}${state.held === null ? '' : `&in=${encodeURIComponent(state.by)}:${state.held.toFixed(6)}`}` : '');
export function inputSaid(text: string) {
  const [by, value] = text.split(' '), now = value === '-' || !Number.isFinite(+value) ? null : +value;
  if (state?.by === by && state.now !== now) set({ ...state, now });
}
