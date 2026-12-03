// The open theme's picture, drawn natively at the size the page shows it, and the edits on their
// way to it. Edits made while a picture is being drawn wait, and only the newest of them is sent;
// a drag or a slider sends "live" edits that redraw without saving, and its end commits them.
import { calm } from './motion';
import { fetchPicture, ORIGIN, send } from './native';
import { getState } from './store';
import type { Bound, Glass, ScreenRect } from './types';

interface Pending {
  inst: string;
  values: Record<string, string>;
  gesture: number;
}

export const pv = {
  rev: 0,           // the newest picture the native side has drawn
  seq: 0,           // numbers what the page asked for, so it can tell which answer is whose
  width: 0,         // its size in device pixels
  height: 0,
  bounds: [] as Bound[],
  screens: [] as ScreenRect[],
  layer: false,     // the picture is the components alone, over a video or scene playing in the page
  spectra: [] as string[],  // panels left out of it ("instance.p1"), which the page draws moving (SpectrumFrames)
  asked: '',        // the size last asked for
  waiting: false,
  pending: null as Pending | null,
  commit: false,
  // What is on the stage: an object URL of the picture, its revision and the request it answered.
  url: '',
  previous: '',     // the picture before a change of wallpaper, fading out over the new one
  shown: 0,
  shownSeq: 0,
  shownLayer: false,
  // The components' glass in the shown picture (glass.tsx), in its pixels: drawn under it where it is
  // a layer, and under a component lifted and moved.
  shownGlass: { width: 0, height: 0, glass: [] as Glass[] },
  wallpaper: '',    // the wallpaper and fit the shown picture has
};

const listeners = new Set<() => void>();
export function subscribePreview(f: () => void) {
  listeners.add(f);
  return () => { listeners.delete(f); };
}
const notify = () => listeners.forEach(f => f());

// Where a scene's or a plugin's frame says its parts are (media.tsx SceneFrames onBounds), in place of
// the wallpaper's marks there were: the stage and the panel beside it hear of it as of any preview.
export function sceneBounds(rects: Bound[]) {
  const before = pv.bounds.filter(b => b.instance === 'wallpaper');
  if (JSON.stringify(before) === JSON.stringify(rects)) return;
  pv.bounds = pv.bounds.filter(b => b.instance !== 'wallpaper').concat(rects);
  notify();
}

// Not when the person asked for less motion, nor once a video would not play here.
export const motion = () => !getState().noVideo && !calm();

let fitTimer = 0;
export function askPreview(width: number, height: number) {
  const key = `${width}x${height}`;
  if (width < 16 || height < 16 || key === pv.asked) return;
  clearTimeout(fitTimer);
  fitTimer = window.setTimeout(() => {
    pv.asked = key;
    send('preview', { width, height, motion: motion(), seq: ++pv.seq });
  }, pv.asked ? 120 : 0);
}
export function requestPreviewAgain() {
  if (!pv.asked) return;
  const [width, height] = pv.asked.split('x').map(Number);
  send('preview', { width, height, motion: motion(), seq: ++pv.seq });
}
export function resetPreview() {
  clearTimeout(fitTimer);
  if (pv.url) URL.revokeObjectURL(pv.url);
  Object.assign(pv, { asked: '', width: 0, height: 0, bounds: [], screens: [], layer: false, spectra: [], url: '', previous: '', shownGlass: { width: 0, height: 0, glass: [] }, wallpaper: '', pending: null, waiting: false, commit: false });
  dropLift();
  notify();
}

export function onPreview(m: { rev: number; seq: number; width: number; height: number; layer: boolean; bounds: Bound[]; screens: ScreenRect[]; spectra?: string[]; glass?: Glass[] }) {
  // The wallpaper's own marks, which a scene's or a plugin's frames bring (sceneBounds), stay until
  // its next frame replaces them, unless the picture brings some of its own.
  const own = m.bounds || [];
  const kept = own.some(b => b.instance === 'wallpaper') ? [] : pv.bounds.filter(b => b.instance === 'wallpaper');
  Object.assign(pv, { rev: m.rev, width: m.width, height: m.height, bounds: own.concat(kept), screens: m.screens || [], layer: !!m.layer, spectra: m.spectra || [], waiting: false });
  notify();
  show(m.rev, m.seq, !!m.layer, { width: m.width, height: m.height, glass: m.glass || [] });
  if (pv.pending) pump();
  else if (pv.commit) {
    pv.commit = false;
    send('commit', { seq: ++pv.seq });
  }
}

function show(rev: number, seq: number, layer: boolean, glass: typeof pv.shownGlass) {
  const open = getState().open;
  const wallpaper = open ? open.wallpaper.ref + '/' + open.fit : '';
  fetchPicture(`${ORIGIN}preview?r=${rev}`).then(url => {
    if (!url) return;
    if (rev < pv.shown) {
      URL.revokeObjectURL(url);
      return;
    }
    const old = pv.url;
    // A new wallpaper or fit: the old picture fades out over the new one.
    const changed = !!old && !!pv.wallpaper && wallpaper !== pv.wallpaper;
    if (pv.previous && pv.previous !== old) URL.revokeObjectURL(pv.previous);
    pv.previous = changed ? old : '';
    Object.assign(pv, { url, shown: rev, shownSeq: seq, shownLayer: layer, shownGlass: glass, wallpaper });
    notify();
    if (old && !changed) URL.revokeObjectURL(old);
  });
}
export function forgetPrevious() {
  if (pv.previous && pv.previous !== pv.url) URL.revokeObjectURL(pv.previous);
  pv.previous = '';
  notify();
}

/* --- edits --- */
let gestures = 0;
export const newGesture = () => ++gestures;

// Live edits during a drag or while a slider moves: the picture follows, settings.ini waits for the end.
export function liveSet(inst: string, values: Record<string, string>, gesture: number) {
  const merged = pv.pending && pv.pending.inst === inst && pv.pending.gesture === gesture ? Object.assign(pv.pending.values, values) : values;
  pv.pending = { inst, values: merged, gesture };
  pump();
}
function pump() {
  if (pv.waiting || !pv.pending) return;
  const p = pv.pending;
  pv.pending = null;
  pv.waiting = true;
  send('setMany', { instance: p.inst, values: p.values, gesture: p.gesture, live: true, seq: ++pv.seq });
}
export function endGesture() {
  pv.commit = true;
  if (!pv.waiting && !pv.pending) {
    pv.commit = false;
    send('commit', { seq: ++pv.seq });
  }
}
export const pendingValues = (inst: string) => (pv.pending && pv.pending.inst === inst ? pv.pending.values : {});

export function edit(op: string, args: Record<string, unknown> = {}) {
  const seq = ++pv.seq;
  send(op, { ...args, seq });
  return seq;
}
export const setValue = (inst: string, key: string, value: string | number) => edit('set', { instance: inst, key, value: String(value) });
// A font file the person picks, kept in the library and made the value of `key` (a font).
export const importFont = (inst: string, key: string) => edit('importFont', { instance: inst, key });
// A picture the person picks, kept in the library and made the value of `key`, a format 2 component's
// <picture> setting (app/src/host.cpp ImportPicture).
export const importPicture = (inst: string, key: string) => edit('importPicture', { instance: inst, key });
// A sound file the person picks, kept in the library and made the value of a plugin's sound setting.
export const importSound = (inst: string, key: string) => edit('importSound', { instance: inst, key });
// A picture, video or sound the person picks for a web wallpaper's file setting (app/src/host.cpp ImportPageFile).
export const importPageFile = (key: string) => edit('importPageFile', { key });
export const setValues = (inst: string, values: Record<string, string>, gesture?: number) => edit('setMany', { instance: inst, values, ...(gesture ? { gesture } : {}) });
export const clearValues = (inst: string, keys: string[]) => edit('clear', { instance: inst, keys });

/* --- lifting a component out of the picture, so a drag moves its pixels at once --- */
// Pictures at the preview's size: the theme without the component, and the component alone over
// nothing. While dragging, the page moves the second over the first; the native side draws the exact
// result once the drag ends. Where components are drawn over it, the first has only those under it,
// and a third has those over it, alone, which the page lays over the one it moves.
export interface Lift {
  inst: string;
  rev: number;
  base: string;
  only: string;
  above: string;  // empty where no component is drawn over it
}
let lift: Lift | null = null;
let held: Lift | null = null;
let fetching = '';

export function prefetchLift(inst: string | null) {
  if (!inst || inst === 'wallpaper' || !pv.width || !pv.url) return;
  const rev = pv.rev, key = inst + '@' + rev;
  if ((lift && lift.inst === inst && lift.rev === rev) || fetching === key) return;
  fetching = key;
  const id = encodeURIComponent(inst);
  const list = getState().open?.instances ?? [];
  const at = list.findIndex(i => i.id === inst);
  const covered = at >= 0 && list.slice(at + 1).some(i => i.visible && !i.missing);
  const asked = covered ? ['below', 'only', 'above'] : ['without', 'only'];
  Promise.all(asked.map(what => fetchPicture(`${ORIGIN}lift/${what}/${id}?r=${rev}`))).then(([base, only, above]) => {
    if (fetching === key) fetching = '';
    if (!base || !only || (covered && !above) || rev !== pv.rev) {
      for (const url of [base, only, above]) if (url) URL.revokeObjectURL(url);
      return;
    }
    if (lift && lift !== held) release(lift);
    lift = { inst, rev, base, only, above: above ?? '' };
  });
}
export const liftFor = (inst: string): Lift | null => (lift && lift.inst === inst && lift.rev === pv.rev ? lift : null);
// While a drag uses a lift it is kept, even once newer pictures make it stale.
export function hold(l: Lift | null) {
  if (held && held !== l && held !== lift) release(held);
  held = l;
}
function release(l: Lift) {
  URL.revokeObjectURL(l.base);
  URL.revokeObjectURL(l.only);
  if (l.above) URL.revokeObjectURL(l.above);
}
function dropLift() {
  if (lift && lift !== held) release(lift);
  lift = null;
  fetching = '';
}
