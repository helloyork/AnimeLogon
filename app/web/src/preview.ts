// The open theme's picture, drawn natively at the size the page shows it, and the edits on their
// way to it. Edits made while a picture is being drawn wait, and only the newest of them is sent;
// a drag or a slider sends "live" edits that redraw without saving, and its end commits them.
import { blendedOver, type Blend } from './blend';
import { calm } from './motion';
import { holdCover, type Covers } from './covers';
import { fetchPicture, ORIGIN, send } from './native';
import { getState } from './store';
import type { Bound, Glass, ScreenRect } from './types';

interface Pending {
  inst: string;
  values: Record<string, string>;
  gesture: number;
}

// How many of the wallpaper's pieces lie under each component that is shown.
export type Levels = Record<string, number>;

export const pv = {
  rev: 0,           // the newest picture the native side has drawn
  seq: 0,           // numbers what the page asked for, so it can tell which answer is whose
  width: 0,         // its size in device pixels
  height: 0,
  // The size of the newest picture that was not reduced for a live edit: the one the stage has a scene's,
  // a plugin's or a web page's frames drawn at. The program that draws them is started for one size, and
  // loads its whole wallpaper first: at the reduced size it would be started when a setting begins to be
  // dragged, and again once it is let go.
  frame: { width: 0, height: 0 },
  bounds: [] as Bound[],
  screens: [] as ScreenRect[],
  layer: false,     // the picture is the components alone, over a video or scene playing in the page
  animated: false,  // the scene under it is the open project's, as it is edited
  moving: [] as string[],   // panels left out of it ("instance.p1"), which the page draws from frames (MovingFrames)
  leaving: [] as string[],  // those the picture still on the stage was drawn without, which the newest has: drawn from frames until it is shown
  blends: {} as Record<string, Blend>,  // what the components that blend with what is under them do it by (blend.ts)
  covers: {} as Covers,     // what covers the components the page draws itself that have a layer over them (covers.tsx)
  pieces: 0,        // how many pieces of the wallpaper lie over the lowest part of it, the components between them (media.tsx ScenePiece)
  asked: '',        // the size last asked for
  waiting: false,
  pending: null as Pending | null,
  commit: false,
  // What is on the stage: an object URL of the picture, its revision and the request it answered.
  url: '',
  urls: [''] as string[],   // where the wallpaper is in pieces, one for each level of them, of the components there; the first is url
  shownPieces: 0,
  shownLevels: {} as Levels,
  framed: false,    // a frame of the wallpaper is on the stage, its pieces over it (stageFrame)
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

const scaled = (rects: Bound[], k: number) =>
  k === 1 ? rects : rects.map(b => ({ ...b, left: b.left * k, top: b.top * k, right: b.right * k, bottom: b.bottom * k }));

// Where a scene's or a plugin's frame says its parts are (media.tsx SceneFrames onBounds), in place of
// the wallpaper's marks there were: the stage and the panel beside it hear of it as of any preview. They
// come in pixels of a frame `width` wide, and are kept in the picture's, as the others are.
export function sceneBounds(frames: Bound[], width: number) {
  const rects = scaled(frames, width > 0 && pv.width > 0 ? pv.width / width : 1);
  const before = pv.bounds.filter(b => b.instance === 'wallpaper');
  if (JSON.stringify(before) === JSON.stringify(rects)) return;
  pv.bounds = pv.bounds.filter(b => b.instance !== 'wallpaper').concat(rects);
  notify();
}

// Not when the person asked for less motion.
export const motion = () => !calm();
// Whether the page plays the video of wallpaper `ref`: where things may move, and not once that video failed to play
// here (media.tsx WallpaperVideo). It is shown as its still from then on, while every other wallpaper goes on moving.
export const plays = (ref: string) => motion() && !getState().unplayable.includes(ref);
// Whether the stage's picture is asked for as one whose parts move. Not where the open theme's video would not play:
// its picture then has the wallpaper in it.
const stageMoves = () => plays(getState().open?.wallpaper.ref ?? '');

let fitTimer = 0;
export function askPreview(width: number, height: number) {
  const key = `${width}x${height}`;
  if (width < 16 || height < 16 || key === pv.asked) return;
  clearTimeout(fitTimer);
  fitTimer = window.setTimeout(() => {
    pv.asked = key;
    send('preview', { width, height, motion: stageMoves(), seq: ++pv.seq });
  }, pv.asked ? 120 : 0);
}
export function requestPreviewAgain() {
  if (!pv.asked) return;
  const [width, height] = pv.asked.split('x').map(Number);
  send('preview', { width, height, motion: stageMoves(), seq: ++pv.seq });
}
export function resetPreview() {
  clearTimeout(fitTimer);
  revoke(pv.urls);
  Object.assign(pv, { urls: [''], pieces: 0, shownPieces: 0, shownLevels: {}, framed: false, asked: '', width: 0, height: 0, frame: { width: 0, height: 0 }, bounds: [], screens: [], layer: false, animated: false, moving: [], leaving: [], blends: {}, covers: {}, url: '', previous: '', shownGlass: { width: 0, height: 0, glass: [] }, wallpaper: '', pending: null, waiting: false, commit: false });
  dropLift();
  notify();
}

export function onPreview(m: { rev: number; seq: number; width: number; height: number; reduced?: boolean; layer: boolean; animated?: boolean; bounds: Bound[]; screens: ScreenRect[]; moving?: string[]; glass?: Glass[]; blends?: Record<string, Blend>; covers?: Covers; pieces?: number; levels?: Levels }) {
  // The wallpaper's own marks, which a scene's or a plugin's frames bring (sceneBounds), stay until
  // its next frame replaces them, unless the picture brings some of its own; in this picture's pixels.
  const own = m.bounds || [];
  const kept = own.some(b => b.instance === 'wallpaper') ? [] : scaled(pv.bounds.filter(b => b.instance === 'wallpaper'), pv.width > 0 ? m.width / pv.width : 1);
  if (!m.reduced || !pv.frame.width) pv.frame = { width: m.width, height: m.height };
  const leaving = [...new Set([...pv.leaving, ...pv.moving])].filter(p => !m.moving?.includes(p));
  Object.assign(pv, { leaving, rev: m.rev, width: m.width, height: m.height, bounds: own.concat(kept), screens: m.screens || [], layer: !!m.layer, animated: !!m.animated, moving: m.moving || [], blends: m.blends || {}, covers: m.covers || {}, pieces: m.pieces || 0, waiting: false });
  notify();
  show(m.rev, m.seq, !!m.layer, { width: m.width, height: m.height, glass: m.glass || [] }, m.pieces || 0, m.levels || {});
  if (pv.pending) pump();
  else if (pv.commit) {
    pv.commit = false;
    send('commit', { seq: ++pv.seq });
  }
}

// A picture loaded and decoded: an <img> (or a background) given its URL then shows it in the very
// frame it is put there, where one given a URL not loaded yet stays empty for a frame or two while it
// loads -- a flash where it takes the place of another picture. The image returned keeps it ready
// while it is held.
export function decoded(url: string): Promise<HTMLImageElement> {
  const img = new Image();
  img.src = url;
  return img.decode().then(() => img, () => img);
}

const revoke = (urls: string[]) => urls.forEach(u => u && URL.revokeObjectURL(u));

// The stage has put a frame of the wallpaper up, its pieces with it, or has none any more. Components that lie under a
// piece are not shown before: they would be seen whole for a moment, over what covers them.
const FRAME_WAIT = 3000;
let frameWaits: (() => void)[] = [];
export function stageFrame(there: boolean) {
  if (pv.framed === there) return;
  pv.framed = there;
  if (there) frameWaits.splice(0).forEach(f => f());
}
const framed = () => pv.framed ? Promise.resolve() : new Promise<void>(ok => {
  frameWaits.push(ok);
  setTimeout(ok, FRAME_WAIT);
});

function show(rev: number, seq: number, layer: boolean, glass: typeof pv.shownGlass, pieces: number, levels: Levels) {
  const open = getState().open;
  const wallpaper = open ? open.wallpaper.ref + '/' + open.fit : '';
  const there = new Set(Object.values(levels));
  Promise.all(Array.from({ length: pieces + 1 }, (_, n) =>
    n === 0 ? fetchPicture(`${ORIGIN}preview?r=${rev}`) : there.has(n) ? fetchPicture(`${ORIGIN}preview?r=${rev}&level=${n}`) : null)).then(async got => {
    const urls = got.map(u => u ?? ''), url = urls[0];
    if (!url) return revoke(urls);
    // On the stage the <img> holds it from then on.
    await Promise.all(urls.filter(u => u).map(decoded));
    if (pieces) await framed();
    if (rev < pv.shown) return revoke(urls);
    const old = pv.url;
    revoke(pv.urls.slice(1));
    // A new wallpaper or fit: the old picture fades out over the new one.
    const changed = !!old && !!pv.wallpaper && wallpaper !== pv.wallpaper;
    if (pv.previous && pv.previous !== old) URL.revokeObjectURL(pv.previous);
    pv.previous = changed ? old : '';
    Object.assign(pv, { url, urls, shownPieces: pieces, shownLevels: levels, shown: rev, shownSeq: seq, shownLayer: layer, shownGlass: glass, wallpaper, ...(rev === pv.rev ? { leaving: [] } : {}) });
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
// A gesture's live edit not sent yet is not sent: what the gesture sets now goes another way (a
// drag that has taken up its lift ends by setting its values at once).
export function dropLive(gesture: number) {
  if (pv.pending && pv.pending.gesture === gesture) pv.pending = null;
}
// A gesture given up, with Esc: the native side puts back what it did, and there is no step of it to undo.
export function cancelGesture(gesture: number) {
  dropLive(gesture);
  send('cancel', { gesture, seq: ++pv.seq });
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
// and a third has those over it, alone, which the page lays over the one it moves; where the wallpaper is in
// pieces, all three are of the components on its level alone. Where a layer of the
// theme is over it, what covers it (covers.tsx) is ready with them.
//
// Each takes the native side a few drawings of the whole theme, so they are fetched ahead: for the
// selected component and the one the pointer is over, once no edit is on its way (the picture it
// brings would make them stale at once), and kept for both, so that pointing at another component
// does not throw away the selected one's. A drag that starts before its lift has come waits for it
// (requestLift) rather than having every step drawn.
export interface Lift {
  inst: string;
  rev: number;
  base: string;
  only: string;
  above: string;  // empty where no component is drawn over it
  images: HTMLImageElement[];  // the three decoded, held so that the stage shows them at once (decoded)
  cover?: string;  // where what covers it is served, held as well; none where no layer is over it
  uncover: () => void;
}
// Ready lifts, for the picture they were fetched with.
const lifts: Lift[] = [];
// The one a drag uses, kept even once newer pictures make it stale.
let held: Lift | null = null;
// Lifts on their way, by component and picture, with what waits for each.
const coming = new Map<string, ((l: Lift | null) => void)[]>();
// The components lifts are wanted for, and the timer that fetches them once the pointer rests.
let wanted: string[] = [];
let wantTimer = 0;
// A new theme or size: what was on its way belongs to the old one.
let generation = 0;
const KEEP = 3;
// Told when a lift for the picture shown is ready (the stage warms the drawing of one, Canvas.tsx).
const liftReady = new Set<() => void>();
export function subscribeLifts(f: () => void) {
  liftReady.add(f);
  return () => { liftReady.delete(f); };
}

// The components to have lifts ready for: the selected one, the one pointed at.
export function wantLifts(insts: (string | null)[]) {
  wanted = [...new Set(insts.filter((i): i is string => !!i && i !== 'wallpaper'))];
  clearTimeout(wantTimer);
  wantTimer = window.setTimeout(fetchWanted, 60);
}
function fetchWanted() {
  if (!pv.width || !pv.url) return;
  if (pv.waiting || pv.pending || pv.commit) {
    wantTimer = window.setTimeout(fetchWanted, 120);
    return;
  }
  for (const inst of wanted) requestLift(inst);
  prune();
}
export const liftFor = (inst: string): Lift | null =>
  lifts.find(l => l.inst === inst && l.rev === pv.rev) ?? (held && held.inst === inst && held.rev === pv.rev ? held : null);
// The lift of `inst` for the picture shown: at once where it is ready, otherwise fetched (or joined
// where it is on its way) and handed to `then` as it comes, even should a newer picture have come
// meanwhile; null if it could not be made, or one drawn over it blends with what is under it, which
// only the native side draws with the one moved under it. Whoever takes a stale one holds it (hold).
export function requestLift(inst: string, then?: (l: Lift | null) => void) {
  if (!pv.width || !pv.url) return then?.(null);
  const ready = liftFor(inst);
  if (ready) return then?.(ready);
  const list = (getState().open?.instances ?? []).filter(i => pv.shownLevels[i.id] === pv.shownLevels[inst]);
  if (blendedOver(inst, list, pv.blends, pv.moving)) return then?.(null);
  const rev = pv.rev, key = inst + '@' + rev, gen = generation;
  const joined = coming.get(key);
  if (joined) {
    if (then) joined.push(then);
    return;
  }
  coming.set(key, then ? [then] : []);
  const id = encodeURIComponent(inst);
  const at = list.findIndex(i => i.id === inst);
  const covered = at >= 0 && list.slice(at + 1).some(i => i.visible && !i.missing);
  const asked = covered ? ['below', 'only', 'above'] : ['without', 'only'];
  const cover = pv.covers[inst], covering = cover ? holdCover(cover) : null;
  Promise.all(asked.map(what => fetchPicture(`${ORIGIN}lift/${what}/${id}?r=${rev}`))).then(async ([base, only, above]) => {
    const made = !!base && !!only && (!covered || !!above) && gen === generation;
    // Decoded before anything takes it up: the first frame of a drag hides the picture and shows these.
    const images = made ? await Promise.all([base!, only!, ...(above ? [above] : [])].map(decoded)) : [];
    await covering?.ready;
    const waiting = coming.get(key) ?? [];
    coming.delete(key);
    if (!made || gen !== generation) {
      for (const url of [base, only, above]) if (url) URL.revokeObjectURL(url);
      covering?.letGo();
      waiting.forEach(f => f(null));
      return;
    }
    const l: Lift = { inst, rev, base: base!, only: only!, above: above ?? '', images, cover, uncover: () => covering?.letGo() };
    if (rev === pv.rev) {
      const old = lifts.findIndex(o => o.inst === inst);
      if (old >= 0) letGo(lifts.splice(old, 1)[0]);
      lifts.push(l);
    }
    waiting.forEach(f => f(l));
    if (!lifts.includes(l) && held !== l) release(l);
    prune();
    if (lifts.includes(l)) liftReady.forEach(f => f());
  });
}
// While a drag uses a lift it is kept, even once newer pictures make it stale.
export function hold(l: Lift | null) {
  const was = held;
  held = l;
  if (was && was !== l) letGo(was);
}
// Lifts for an older picture are let go, and of those for components no longer wanted, all but the
// newest few.
function prune() {
  const current = lifts.filter(l => l.rev === pv.rev);
  const sought = current.filter(l => wanted.includes(l.inst));
  const room = Math.max(0, KEEP - sought.length);
  const spare = room ? current.filter(l => !wanted.includes(l.inst)).slice(-room) : [];
  const kept = lifts.filter(l => sought.includes(l) || spare.includes(l));
  const gone = lifts.filter(l => !kept.includes(l));
  lifts.splice(0, lifts.length, ...kept);
  gone.forEach(letGo);
}
// Released unless still kept or held.
function letGo(l: Lift) {
  if (l !== held && !lifts.includes(l)) release(l);
}
function release(l: Lift) {
  URL.revokeObjectURL(l.base);
  URL.revokeObjectURL(l.only);
  if (l.above) URL.revokeObjectURL(l.above);
  l.uncover();
}
function dropLift() {
  ++generation;
  for (const l of lifts.splice(0)) letGo(l);
  coming.clear();
  wanted = [];
  clearTimeout(wantTimer);
}
