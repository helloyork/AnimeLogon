// The Editor's panel of what the theme leaves to whoever uses it (its exposed properties): whether it is open in place
// of the list of layers, which setting or group in it is selected, the values tried out on the stage, and the theme
// page's settings as the native side writes them for those values (projectTry, app/src/host_stage.cpp), which the
// panel shows as the theme page in the library will. Kept apart from the page's state, as the bone tool is.
import { useSyncExternalStore } from 'react';
import { send } from '../native';
import { keyboardTo } from './keyplace';
import { askStage } from './stageclock';
import type { Setting } from '../types';

export interface Exposed {
  open: boolean;
  sel: string;                     // a row's key (exposedrows.ts): "s:<id>" or "g:<label>"; empty for none
  trial: Record<string, string>;   // the values tried out, by setting id
  preview: Setting[] | null;       // the theme page's settings for them, once the native side has said
}
let state: Exposed = { open: false, sel: '', trial: {}, preview: null };
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
const set = (change: Partial<Exposed>) => {
  state = { ...state, ...change };
  listeners.forEach(f => f());
};
export const exposed = () => state;
export const useExposed = () => useSyncExternalStore(listen, exposed);

// Opened, the stage shows what was tried out before; closed, the scene as it is.
export function openExposed(open: boolean, sel = state.sel) {
  const was = state.open;
  if (open === was && sel === state.sel) return;
  set({ open, sel, ...(open ? {} : { trial: {}, preview: null }) });
  if (open === was) return;
  // What was pressed went with what stood in its place, and nothing else has the keyboard for it.
  keyboardTo('panel');
  send('projectTry', { values: open ? state.trial : {} });
}
export const selectExposed = (sel: string) => set({ sel });

// A value tried out, or with null the setting's own again; none of them is the theme's or the project's.
export function tryValue(id: string, value: string | null) {
  const trial = { ...state.trial };
  if (value === null) delete trial[id];
  else trial[id] = value;
  set({ trial });
  askPreview();
}
export function tryNone() {
  set({ trial: {} });
  askPreview();
}

// What the theme page would show, asked again after the scene has changed.
export function askPreview() {
  if (state.open) send('projectTry', { values: state.trial });
}
// Answered, the stage has the values too: where it stands still it is asked for, as no frame is on its way that has them.
export function previewTook(settings: Setting[]) {
  if (state.open) set({ preview: settings });
  askStage();
}
