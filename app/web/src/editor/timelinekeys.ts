// The keys of the timeline, wherever in it the focus is and, once it was pressed, where nothing has the focus
// (keyplace.ts). What is done with the keys selected is the view's that shows, the dope sheet or the curves (`viewKeys`);
// of the rest, Space plays and pauses, and Escape goes back from the clip that is open. Delete never goes past the
// timeline: with no keys selected it does nothing.
import { headHeld, leaveClip, openNow, playHead } from './clipview';
import { keysMoving, shiftSelected } from './keydrag';
import { copySelected, keyTracks, keying, pasteHere, selectSheet } from './keying';
import { edit, selectedLayer } from './scene';
import { keysOfSelection, selectKeys, trackKey, tracksByKey, type SheetRow } from './sheet';
import { keyRemove, type TrackRef } from './tracks';
import type { ProjectScene } from '../types';

// Of a key press, what is read here: the page's own or React's.
export interface Press { key: string; shiftKey: boolean; ctrlKey: boolean; metaKey: boolean; altKey: boolean; repeat?: boolean }
type Takes = (e: Press) => boolean;

let view: Takes | null = null;
// The view that shows takes the keys, until it is told to stop.
export function viewKeys(takes: Takes) {
  view = takes;
  return () => { if (view === takes) view = null; };
}

const isDelete = (e: Press) => e.key === 'Delete' || e.key === 'Backspace';
// Whether a control that has the focus in the timeline takes this key itself, or a person would think it does: a button
// Space, a list the letters and arrows.
const ofControl = (e: Press) => !isDelete(e) && e.key !== 'Escape' && !e.ctrlKey && !e.metaKey;

// True where the timeline took the key. `control`: a button, a list or the ruler in it has the focus.
export function timelineKey(e: Press, control = false): boolean {
  if (control && ofControl(e)) return false;
  // Held down, it deletes once: what is selected goes only when the keys have gone.
  if (isDelete(e) && e.repeat) return true;
  // Back from a clip whatever is selected in it: what was is let go of with it.
  if (e.key === 'Escape' && openNow() && !keysMoving()) {
    if (keying().selected.size || keying().picked.length) selectSheet(new Map());
    leaveClip();
    return true;
  }
  if (view?.(e)) return true;
  if (e.key === ' ' && !e.ctrlKey && !e.metaKey && !e.altKey && !e.shiftKey) {
    if (!e.repeat) playHead(headHeld());
    return true;
  }
  return isDelete(e);
}

/* --- the dope sheet's --- */
// The keys of every track these rows are of.
export function keysOfRows(rows: SheetRow[], s: ProjectScene) {
  const tracks = tracksByKey(s), refs = new Map<string, TrackRef>();
  for (const row of rows) for (const ref of row.of) refs.set(trackKey(ref), ref);
  return [...refs].flatMap(([key, ref]) => (tracks.get(key)?.motion.keys ?? []).map(k => ({ ref, at: +k.at })));
}
export function removeSelectedKeys() {
  const sel = keying().selected;
  // They are let go of once they are gone (keepSheet), so that undo knows what was selected.
  if (sel.size) void edit(keysOfSelection(sel).map(k => keyRemove(k, k.at)));
}
// `rows` as they show; `step`, how far an arrow key moves what is selected.
export function sheetKey(e: Press, { rows, s, step }: { rows: SheetRow[]; s: ProjectScene; step: number }): boolean {
  const mod = e.ctrlKey || e.metaKey, sel = keying().selected, low = e.key.toLowerCase();
  if (isDelete(e) && sel.size) removeSelectedKeys();
  else if (mod && low === 'c') copySelected();
  else if (mod && low === 'v') pasteHere(selectedLayer()?.id ?? null);
  else if (mod && low === 'a') selectSheet(selectKeys(new Map(), keysOfRows(rows, s), 'only'));
  else if (e.key === 'Escape' && sel.size) selectSheet(new Map());
  else if (!mod && !e.altKey && low === 'k') keyTracks();
  else if ((e.key === 'ArrowLeft' || e.key === 'ArrowRight') && sel.size && !mod && !e.altKey) void shiftSelected(sel, s, (e.key === 'ArrowLeft' ? -1 : 1) * (e.shiftKey ? 10 : 1) * step);
  else return false;
  return true;
}
