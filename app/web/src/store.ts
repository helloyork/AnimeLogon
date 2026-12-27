// The page's state: what the native side last said (environment, library, open theme) and where
// the person is (page, tab, selection, dialogs). Components read it with useStore; only actions
// here change it.
import { useSyncExternalStore } from 'react';
import { onCalmChange } from './motion';
import { list, setLang, t, tn, type Key } from './i18n';
import { componentLayerUrl, EDITOR, listen, send } from './native';
import { endGesture, liveSet, newGesture, onPreview, pv, requestPreviewAgain, resetPreview, setValues } from './preview';
import { onSnapshot } from './editor/eyedropper';
import { previewTook } from './editor/exposed';
import { thumbMade } from './editor/fxthumbs';
import { keysAt } from './editor/keying';
import { presetAnswered, setPresetPictures, setPresets } from './editor/ownpresets';
import { flushDrafts } from './feed/drafts';
import { arranged } from './library/arrange';
import { askHit, CAMERA, chainOf, effectOf, findLayer, isGround, setArea, setCatalog, setEyesFound, setEyesReach, setHit, setOffsets, setWeights } from './editor/scene';
import type { PublishForm } from './steam/publish';
import type { Bound, ComponentLog, Environment, Feed, FeedValue, FromNative, ImportKind, Instance, Library, Monitor, OpenTheme, Part, PluginArriving, ComponentCapabilities, Project, ProjectAnswer, RecentProject, Rotation, RotationPeriod, SceneControls, StackItem, ThemeEntry, ThemeLayer, ThemePage, Workshop } from './types';

export type Tab = 'mine' | 'feed' | 'components' | 'discover' | 'settings';
// What the settings page points out when asked to: the switch, or one of the sound settings.
export type Reveal = 'switch' | 'sound' | 'video-sound' | 'greeting-sound' | 'plugins';

export interface Selection {
  // An instance's id, a layer's, 'wallpaper' for what the wallpaper draws, or THEME_SETTINGS. With none, what
  // is under them all is shown: the theme in the first window, its background in the Editor.
  // A layer of a project's animated picture goes by its own id too (editor/scene.ts).
  inst: string | null;
  part: string | null;  // p1, or p1.l1.t1; of a picture's layer, one of its effects
}

// The settings of a project's theme as a whole, in the Editor's list; not an id an instance can have.
export const THEME_SETTINGS = '#theme';

export type Dialog = { id: number } & (
  | { kind: 'problem'; text: string; title?: string }
  | { kind: 'monitor'; theme: string }
  | { kind: 'name'; title: string; value: string; action: string; free?: boolean; run: (name: string) => void }  // `free`: no administrator is asked
  | { kind: 'credit'; theme: string }  // a theme's author and credit, to change
  | { kind: 'confirm'; title: string; body: string[]; action: string; elevated?: boolean; run: () => void }
  | { kind: 'presets' }  // the author's own presets: to rename, delete, export and import (dialogs/Presets.tsx)
  | { kind: 'shortcuts' }  // the Editor's keys (dialogs/Shortcuts.tsx)
  | { kind: 'wallpaper' }
  | { kind: 'copyComponents' }  // the open theme's components, to other themes
  | { kind: 'rotation'; list: number }  // themes to add to one of the rotation's lists (0 the main list, n the n-th period)
  | { kind: 'workshop'; wallpaper: boolean }  // with `wallpaper`, one, for the open theme
  | { kind: 'import' }  // what to import
  | { kind: 'pluginWarning'; plugins: PluginArriving[] }  // before a plugin's program comes in
  | { kind: 'capabilities'; what: 'component' | 'theme'; count: number; components: ComponentCapabilities[] }  // what components coming in can do
  | { kind: 'replaceTheme'; name: string }  // whether a theme built in another folder is replaced by the one being built
  | { kind: 'export'; theme: string; pictures: number; fonts: boolean }  // whether a theme's or the project's pictures are exported with it, and a theme's fonts beside it
  // A theme or component of the person's, to the Steam Workshop, or with '' an item's details; `form` and
  // `error` after an upload that failed.
  | { kind: 'publish'; source: string; form?: PublishForm; error?: string }
  | { kind: 'publishComponent' }  // which component to publish
  | { kind: 'age' }  // the date of birth, before mature Workshop items are shown
  | { kind: 'componentLog'; component: string; name: string }  // a component's logs (state.componentLog)
);

export interface State {
  env: Environment;
  lib: Library | null;
  open: OpenTheme | null;
  project: Project | null;          // the Editor's: the project whose theme is open
  recent: RecentProject[] | null;   // the projects opened before, the last first; null until asked for
  moved: number;                    // the last move of the stack the native side has made (stacking.tsx)
  clock: string;                    // the clock as the logon screen words it now
  view: 'library' | 'theme' | 'rotation';
  rotationList: number;             // on the rotation's page: the list whose settings are shown
  tab: Tab;
  sel: Selection;
  // Which page of the open theme the stage shows and the panel lists: the lock screen, or the
  // sign-in screen of a theme that has something there (pagesOf).
  themePage: ThemePage;
  also: string[];                   // layers of a project's picture selected beside sel.inst
  inGroup: string | null;           // the group of it that was gone into: what is in it is picked by itself
  stageWhy: string;                 // why the picture on the stage is not the newest, or empty
  screen: number;                   // spanning with components on every screen: which copy was clicked
  hover: { inst: string; pk: string | null } | null;  // what the pointer is over, on the stage or in the list
  busy: { label: string; percent: number; cancellable: boolean } | null;
  diagnosing: boolean;              // the diagnostics are being written (settings page)
  unplayable: string[];             // the video wallpapers that would not play here: each is its still from then on
  tick: number;                     // the minute, so pictures with a clock are fetched again
  dialogs: Dialog[];
  lock: { theme: string; ratio?: number } | null;
  workshop: Workshop | null;        // Wallpaper Engine's wallpapers, as last looked for
  // A setting to point out, because the icon in the system tray opened the app at it. A new object
  // each time it is asked for; the settings page clears it once it has.
  // Or a sound setting, because something on a theme's page would play sound that is switched off.
  reveal: { what: Reveal } | null;
  // The setup wizard fills the window: from when the native side says setup is pending until the
  // person, AnimeLogon switched on, goes on to the library from its last page.
  setup: boolean;
  // The Feed page's cards as the native side last said, and the component whose card to bring into
  // view (a theme's page asked for it); a new object each time it is asked for.
  feed: Feed | null;
  feedFocus: { component: string } | null;
  // The theme whose cards the Feed page shows, or FEED_OTHER for the components no theme holds;
  // null until the page is first entered after the app starts, when it takes the library's.
  feedTheme: string | null;
  // On a theme's page, the panel lists the components to add in place of the adjustments; the one
  // pointed at in that list shows, faded, on the stage where it would go.
  adding: boolean;
  addUnder: boolean;                // it goes under every layer, rather than on top
  addHover: string | null;
  // In the Editor, the effect browser is there in place of the adjustments (editor/EffectBrowser.tsx).
  browsing: boolean;
  // The logs and last crash of the component whose details are open, as the native side last read
  // them (asked for with the op componentLog when the details open).
  componentLog: ComponentLog | null;
}

let state: State = {
  env: { on: false, installed: false, setupPending: false, others: [], version: '', update: { state: 'checking', version: '', host: '', link: false }, scenes: false, web: false, battery: true, power: 'mains', user: '', accountPicture: false, lang: '', langChoice: '', library: { dir: '', away: false }, wallpaperEngine: false, steam: false, examples: [], importable: { video: [], picture: [], scene: [], package: [] }, monitors: [], fonts: [], devices: [], gpus: [], gpuAuto: '', gpuWindows: 'none', feedLocked: false, elevated: false },
  lib: null,
  open: null,
  project: null,
  recent: null,
  moved: 0,
  clock: '',
  view: 'library',
  rotationList: 0,
  tab: 'mine',
  sel: { inst: null, part: null },
  themePage: 'lock',
  also: [],
  inGroup: null,
  stageWhy: '',
  screen: 0,
  hover: null,
  busy: null,
  diagnosing: false,
  unplayable: [],
  tick: 0,
  dialogs: [],
  lock: null,
  workshop: null,
  reveal: null,
  setup: false,
  feed: null,
  feedFocus: null,
  feedTheme: null,
  adding: false,
  addUnder: false,
  addHover: null,
  browsing: false,
  componentLog: null,
};
const listeners = new Set<() => void>();

export const getState = () => state;
export function setState(patch: Partial<State>) {
  state = { ...state, ...patch };
  for (const f of listeners) f();
}
export const subscribe = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const useStore = () => useSyncExternalStore(subscribe, getState, getState);

/* --- toasts: shown by the Toaster in App --- */
// A toast's button: its label, and the message it sends the native side.
export interface ToastAction { label: string; op: string; args?: Record<string, unknown> }
const toastListeners = new Set<(text: string, action?: ToastAction) => void>();
export const onToast = (f: (text: string, action?: ToastAction) => void) => {
  toastListeners.add(f);
  return () => { toastListeners.delete(f); };
};
export const toast = (text: string, action?: ToastAction) => toastListeners.forEach(f => f(text, action));

// Puts `text` on the clipboard, and says so. The page's origin is a secure one, so the clipboard API
// is there; should it refuse, a selected text area is copied the older way.
export async function copyText(text: string) {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    const area = document.createElement('textarea');
    area.value = text;
    area.style.position = 'fixed';
    area.style.opacity = '0';
    document.body.appendChild(area);
    area.select();
    document.execCommand('copy');
    area.remove();
  }
  toast(t('msg.copied'));
}

/* --- dialogs --- */
let dialogSeq = 0;
// A dialog as it is asked for, before it has an id.
type NewDialog = Dialog extends infer D ? (D extends Dialog ? Omit<D, 'id'> : never) : never;
export function openDialog(d: NewDialog) {
  setState({ dialogs: [...state.dialogs, { ...d, id: ++dialogSeq } as Dialog] });
}
// In place of one of its kind that is open: what is asked again, as a page loaded again asks for (host_page.cpp
// `ready`), is one question with one answer, which must never be given to another.
function openOnlyDialog(d: NewDialog) {
  setState({ dialogs: state.dialogs.filter(x => x.kind !== d.kind) });
  openDialog(d);
}
export function closeDialog(id: number) {
  setState({ dialogs: state.dialogs.filter(d => d.id !== id) });
}

/* --- what the library says --- */
// The open project's theme is among the native side's, as its page works as any theme's does; it is kept
// apart here, so that no list of themes has it. A state may name it before the project is known, or after
// it was closed: every project known here is kept in mind.
const projects = new Set<string>();
let projectTheme: ThemeEntry | undefined;
function installed(lib: Library): Library {
  projectTheme = lib.themes.find(t => projects.has(t.id));
  return projectTheme ? { ...lib, themes: lib.themes.filter(t => !projects.has(t.id)) } : lib;
}
export const themeOf = (id: string) => state.lib?.themes.find(t => t.id === id) ?? (projectTheme?.id === id ? projectTheme : undefined);
// A theme whose arrangement is someone else's, as far as this computer knows: it came from the Workshop or
// with a plugin, or names an author. A Wallpaper Engine wallpaper names one too, but only its picture is theirs.
export const byOthers = (t: ThemeEntry) => !t.builtIn && (!state.lib?.forProjects.includes(t.id) || (!!t.author && !t.credit.workshop));
export const perMonitor = () => state.lib?.settings.monitorMode === 'per-monitor';
export const spanning = () => state.lib?.settings.monitorMode === 'span' && state.env.monitors.length > 1;
export function mainMonitor(): Monitor {
  const ms = state.env.monitors;
  return ms.find(m => m.primary) || ms[0] || { key: '', name: t('monitor.name', { n: 1 }), model: '', place: 'main', left: 0, top: 0, width: 16, height: 9, primary: true };
}
// Where a display is beside the main one: the main display, right of the main display…
export const placeOf = (m: Monitor) => t(`monitor.place.${m.place}` as Key);
// A display's name, with where it is when another display has the same name.
export function displayName(m: Monitor) {
  return state.env.monitors.some(o => o.key !== m.key && o.name === m.name) ? t('monitor.with_place', { name: m.name, place: placeOf(m) }) : m.name;
}
// A slice of the wall of displays, in fractions of its width and height.
export interface Slice {
  key: string;
  x: number;
  y: number;
  w: number;
  h: number;
  primary: boolean;
}
// Spanning: where each display is on the wall, as the pictures of it place them, in the displays'
// order (the main one first). Empty when not spanning.
export function wallSlices(): Slice[] {
  if (!spanning()) return [];
  const ms = state.env.monitors;
  const left = Math.min(...ms.map(m => m.left)), top = Math.min(...ms.map(m => m.top));
  const width = Math.max(...ms.map(m => m.left + m.width)) - left, height = Math.max(...ms.map(m => m.top + m.height)) - top;
  const main = mainMonitor();
  return ms.map(m => ({ key: m.key, x: (m.left - left) / width, y: (m.top - top) / height, w: m.width / width, h: m.height / height, primary: m.key === main.key }));
}
export function screenTheme(key: string) {
  const id = state.lib?.settings.screens[key];
  return id && themeOf(id) ? id : state.lib?.current || '';
}
// The display a theme is shown on: the one it is applied to in per-monitor mode, otherwise the main one.
export function screenOf(id: string) {
  return (perMonitor() && state.env.monitors.find(m => state.lib?.settings.screens[m.key] === id)) || mainMonitor();
}
// What a theme's pictures are shaped like: the wall of every display when spanning, else its display.
export function shapeOf(id: string) {
  if (!spanning()) return screenOf(id);
  const ms = state.env.monitors;
  const left = Math.min(...ms.map(m => m.left)), top = Math.min(...ms.map(m => m.top));
  return { width: Math.max(...ms.map(m => m.left + m.width)) - left, height: Math.max(...ms.map(m => m.top + m.height)) - top };
}
export function usedOn(id: string): string[] {
  if (!state.lib) return [];
  if (!perMonitor()) return state.lib.current === id ? [t('theme.in_use')] : [];
  const ms = state.env.monitors.filter(m => screenTheme(m.key) === id);
  return ms.length && ms.length === state.env.monitors.length ? [t('monitor.all')] : ms.map(displayName);
}
const KINDS: Record<string, Parameters<typeof t>[0]> = {
  scene: 'kind.scene', video: 'kind.video', image: 'kind.image', plugin: 'kind.plugin', builtin: 'kind.builtin', none: 'kind.none', missing: 'kind.missing',
};
export const kindName = (k: string) => (KINDS[k] ? t(KINDS[k]) : '');

/* --- the open theme --- */
export function instOf(id: string | null): Instance | SceneControls | undefined {
  const t = state.open;
  if (!t || !id) return undefined;
  return id === 'wallpaper' ? t.wallpaper.scene : t.instances.find(i => i.id === id);
}
export const layerOf = (id: string | null): ThemeLayer | undefined => state.open?.layers.find(l => l.id === id);
export const multiPanel = (id: string | null) => {
  const i = instOf(id);
  return !!i && (i.panels ?? 1) > 1;
};
// The panel the chosen part is on (p2 for p2.l1.t1), or null when no part is chosen or the part is
// the whole component's (a format 2 component's reflection): the stage then treats the component
// as chosen as a whole.
// The panel selected: p1 of p1.l1.t1; or, on the wallpaper, one of a plugin's parts, whose key is its
// own panel (types.ts Part.page).
export const panelOf = (sel: Selection) =>
  sel.part && /^p\d+(\.|$)/.test(sel.part) ? sel.part.split('.')[0]
    : sel.inst === 'wallpaper' && sel.part && state.open?.wallpaper.scene?.parts.some(p => p.key === sel.part && p.page) ? sel.part : null;
export const panelKey = (sel: Selection) => panelOf(sel) ?? 'p1';

/* --- navigation --- */
// The Editor, to make a new project of theme `id`, or as it is.
export const openEditor = (id = '') => send('editor', { theme: id });
// The theme library, from the Editor.
export const showLibrary = () => send('showMain', { what: 'library' });
// A theme's page is the first window's, under the library's tab.
export function openTheme(id: string) {
  if (EDITOR) return send('showMain', { what: 'theme:' + id });
  resetPreview();
  setState({ view: 'theme', tab: 'mine', sel: { inst: null, part: null }, themePage: 'lock', adding: false, addHover: null, browsing: false });
  send('open', { theme: id, seq: ++pv.seq });
}
// Back to the library, closing the open theme.
export function leaveTheme() {
  send('close');
  setState({ view: 'library', tab: 'mine', sel: { inst: null, part: null }, themePage: 'lock', hover: null, adding: false, addHover: null, browsing: false });
}

/* --- the pages of a theme --- */
// The pages the open theme has something on. The lock screen always; the sign-in screen when its
// plugin's program draws parts there. The two are pages of one kind: what each holds is listed by
// the same panel and placed on the same stage, and which page may hold what is the native side's to
// say (app/src/library.cpp), so that the sign-in screen can later hold what the lock screen does.
export function pagesOf(t: OpenTheme | null = state.open): ThemePage[] {
  const parts = t?.wallpaper.scene?.parts ?? [];
  return parts.some(p => p.page === 'sign-in') ? ['lock', 'sign-in'] : ['lock'];
}
// The parts of the open theme's wallpaper on a page: a plugin's, drawn by its program.
export const partsOn = (page: ThemePage): Part[] => (state.open?.wallpaper.scene?.parts ?? []).filter(p => (p.page ?? 'lock') === page);
// The page a mark on the stage belongs to: a part's own page; the components and anything else are
// on the lock screen.
export function pageOfBound(b: Bound): ThemePage {
  if (b.instance !== 'wallpaper') return 'lock';
  return state.open?.wallpaper.scene?.parts.find(p => p.key === b.key)?.page ?? 'lock';
}
export function showPage(page: ThemePage) {
  if (page === state.themePage || !pagesOf().includes(page)) return;
  // The marks of the program's parts are those of the frame shown, which is the other page's now.
  pv.bounds = pv.bounds.filter(b => b.instance !== 'wallpaper');
  setState({ themePage: page, sel: { inst: null, part: null }, hover: null, adding: false, addHover: null, browsing: false });
}

/* --- adding components on a theme's page --- */
// Where a component dropped on the stage is to go, in fractions of the stage, until the native side
// says which instance it became.
// One added under every layer of a project's picture: which component, and the gesture its adding is, which its
// place set after is part of, so that they are one step to undo (placeUnder).
let dropAt: { x: number; y: number } | null = null, under = '', underGesture = 0;
export function addComponent(component: string, at?: { x: number; y: number }) {
  dropAt = at ?? null;
  under = state.addUnder && !at && state.project ? component : '';
  underGesture = under ? newGesture() : 0;
  send('add', { component, ...(state.addUnder ? { to: 0 } : {}), ...(underGesture ? { gesture: underGesture } : {}), seq: ++pv.seq });
  setState({ adding: false, addHover: null });
}
// The list of components to add, for one on top of the others or with `under` one under every layer.
export function startAdding(under = false) {
  underPlaces.clear();
  setState({ adding: true, addUnder: under, addHover: null, browsing: false });
}
// The effect browser, for an effect on the layer selected.
export const startBrowsing = () => setState({ browsing: true, adding: false, addHover: null });
// What centres an instance's first panel on `at`, in fractions of its display: its offsets are percentages of
// the display from the anchor (editor/geometry.ts), so one its component pins is let go of.
function centredOn(instance: string, at: { x: number; y: number }) {
  const pct = (f: number) => String(Math.round(Math.max(-50, Math.min(50, (f - 0.5) * 100)) * 10) / 10);
  const pinned = instOf(instance)?.parts?.some(p => p.adjustments.some(a => a.key === 'p1.pin' && a.value === 'true'));
  return { 'p1.anchor': 'center', 'p1.offset-x': pct(at.x), 'p1.offset-y': pct(at.y), ...(pinned ? { 'p1.pin': 'false' } : {}) };
}
// The new instance's first panel, centred on where it was dropped.
function placeDropped(instance: string) {
  const at = dropAt;
  dropAt = null;
  if (!at) return;
  liveSet(instance, centredOn(instance, at), newGesture());
  endGesture();
}

// Where a component added under every layer of a project's picture goes, as the list shows it while it is pointed at
// (Canvas.tsx) and as it is placed once added: where its own settings put it, unless the layers would hide most of it
// there. Then, of some places across the picture, the nearest where they cover some of it and leave most to be seen,
// so that it is seen to be under them; where none does, the one they cover least. Its middle `from` and `to`, in
// fractions of the stage, and how many of nine points of it they cover there. Found once for each component while the
// list is open.
export interface UnderPlace { from: { x: number; y: number }; to: { x: number; y: number }; covered: number }
const underPlaces = new Map<string, Promise<UnderPlace | null>>();
export function underPlace(component: string): Promise<UnderPlace | null> {
  let place = underPlaces.get(component);
  if (!place) underPlaces.set(component, (place = findUnderPlace(component)));
  return place;
}
// Most of nine points of it that the layers may cover where it is still seen well enough.
const LEAVES_SEEN = 4;
async function findUnderPlace(component: string): Promise<UnderPlace | null> {
  const width = pv.width, height = pv.height;
  if (!width || !height) return null;
  // What it draws by itself where it places itself on the stage (native.ts componentLayerUrl), as a box.
  const box = await drawnBox(componentLayerUrl(component, width, height, state.tick));
  if (!box) return null;
  const w = box.right - box.left, h = box.bottom - box.top, from = { x: (box.left + box.right) / 2, y: (box.top + box.bottom) / 2 };
  // How many of nine points of it a layer other than the background is over, or a component, centred at `c`.
  const others = pv.bounds.filter(b => b.instance !== 'wallpaper');
  const covered = async (c: { x: number; y: number }) => {
    const points = [0.15, 0.5, 0.85].flatMap(v => [0.15, 0.5, 0.85].map(u => ({ x: c.x + (u - 0.5) * w, y: c.y + (v - 0.5) * h })));
    const tops = await Promise.all(points.map(q => askHit(q.x, q.y)));
    return points.filter((q, i) => (tops[i][0] && !isGround(tops[i][0]))
      || others.some(b => q.x * width >= b.left && q.x * width <= b.right && q.y * height >= b.top && q.y * height <= b.bottom)).length;
  };
  const here = await covered(from);
  if (here <= LEAVES_SEEN) return { from, to: from, covered: here };
  // Some places across and down the picture, inside it with a little room.
  const span = (size: number, n: number) => Array.from({ length: n }, (_, i) => (size >= 0.9 ? 0.5 : 0.03 + size / 2 + ((0.94 - size) * i) / (n - 1)));
  const places = span(h, 3).flatMap(y => span(w, 5).map(x => ({ x, y })));
  const counts = await Promise.all(places.map(covered));
  const far = (a: { x: number; y: number }) => Math.hypot(a.x - from.x, a.y - from.y);
  const partly = (n: number) => n > 0 && n <= LEAVES_SEEN;
  let best = -1;
  places.forEach((c, i) => {
    if (best < 0) best = i;
    else if (partly(counts[i]) !== partly(counts[best])) { if (partly(counts[i])) best = i; }
    else if (partly(counts[i]) ? far(c) < far(places[best]) : counts[i] < counts[best] || (counts[i] === counts[best] && far(c) < far(places[best]))) best = i;
  });
  return counts[best] < here ? { from, to: places[best], covered: counts[best] } : { from, to: from, covered: here };
}
// The box of what is not transparent in a picture, in fractions of it; null for none.
async function drawnBox(url: string): Promise<{ left: number; top: number; right: number; bottom: number } | null> {
  try {
    const picture = await createImageBitmap(await (await fetch(url)).blob());
    // A quarter of its size is near enough.
    const w = Math.max(1, Math.round(picture.width / 4)), h = Math.max(1, Math.round(picture.height / 4));
    const g = new OffscreenCanvas(w, h).getContext('2d')!;
    g.drawImage(picture, 0, 0, w, h);
    picture.close();
    const a = g.getImageData(0, 0, w, h).data;
    let left = w, top = h, right = -1, bottom = -1;
    for (let y = 0; y < h; y++)
      for (let x = 0; x < w; x++)
        if (a[(y * w + x) * 4 + 3] > 8) {
          if (x < left) left = x;
          if (x > right) right = x;
          if (y < top) top = y;
          if (y > bottom) bottom = y;
        }
    return right < 0 ? null : { left: left / w, top: top / h, right: (right + 1) / w, bottom: (bottom + 1) / h };
  } catch {
    return null;
  }
}
// The component just added under every layer goes to `to`, the middle of it in fractions of the stage, in the gesture it
// was added in: one step with its adding, called that.
export function moveAddedUnder(instance: string, to: { x: number; y: number }) {
  setValues(instance, centredOn(instance, to), underGesture);
}
// The component just added there is placed so, and it is said whether it was moved and whether the layers cover it.
async function placeUnder(instance: string) {
  const component = under;
  under = '';
  if (!component) return;
  const place = await underPlace(component);
  // The state that has it comes after the word that it was added; gone meanwhile, by undo, it is left alone.
  const there = () => !!state.open?.instances.some(i => i.id === instance);
  for (let i = 0; i < 80 && !there(); i++) await new Promise(r => setTimeout(r, 50));
  if (!place || !there()) return;
  const moved = place.to !== place.from;
  if (moved) moveAddedUnder(instance, place.to);
  toast(t(moved ? 'layers.added_under_moved' : place.covered ? 'layers.added_under_hidden' : 'layers.added_under'));
}

/* --- the order the open theme's components and layers are drawn in --- */
// The open theme's instances come from the bottom up: a later one is drawn over an earlier one.
export const stackIndex = (id: string) => state.open?.instances.findIndex(i => i.id === id) ?? -1;
export const stackItem = (id: string | null): StackItem | undefined => state.open?.stack.find(i => i.id === id);
// Moves an item of the stack to place `to` of it, counted from the bottom. Where it may go is the native
// side's to say (types.ts StackItem). Returns the move's number, which `moved` comes to once it is made.
export function moveTo(id: string, to: number) {
  send('move', { item: id, to, seq: ++pv.seq });
  return pv.seq;
}
export type Restack = 'front' | 'forward' | 'backward' | 'back';
// The place `how` takes an item to, or null where it would stay where it is.
export function placeFor(id: string, how: Restack): number | null {
  const item = stackItem(id);
  if (!item) return null;
  if (how === 'forward' || how === 'backward') return item[how];
  return item[how === 'front' ? 'forward' : 'backward'] === null ? null : how === 'front' ? item.highest : item.lowest;
}
export function restack(id: string, how: Restack) {
  const to = placeFor(id, how);
  if (to !== null) moveTo(id, to);
}

/* --- projects, in the Editor --- */
export const askRecent = () => send('projectRecent');
// What is done with one of those opened before, none of them open here; the list comes again after each.
export const renameRecent = (p: RecentProject) =>
  openDialog({ kind: 'name', title: t('dialog.rename_project.title'), value: p.name, action: t('dialog.rename.action'), free: true, run: name => send('projectListRename', { folder: p.folder, name }) });
export const showRecent = (p: RecentProject) => send('projectListShow', { folder: p.folder });
export function removeRecent(p: RecentProject) {
  send('projectListRemove', { folder: p.folder });
  toast(t('projects.removed', { name: p.name }));
}
// Where a new project goes: a folder of its own in Documents, or with `choose` one the person picks each
// time. Kept in the page's own storage.
const CHOOSE = 'projects.choose';
export function choosesFolder(): boolean {
  try {
    return localStorage.getItem(CHOOSE) === 'yes';
  } catch {
    return false;
  }
}
export function setChoosesFolder(on: boolean) {
  try {
    localStorage.setItem(CHOOSE, on ? 'yes' : 'no');
  } catch { /* for this time only */ }
}
// A new project of a picture or a video the person picks, of nothing, or of an installed theme of theirs.
// It opens in place of the one open, which is saved.
export const newProject = (from: 'picture' | 'video' | 'empty' | 'theme', theme = '') => send('projectNew', { from, theme, choose: choosesFolder() });
// One of an example, called as the example is.
export const newFromExample = (example: string) => send('projectNew', { from: 'example', example, choose: choosesFolder() });
// One opened before, or without `folder` one the person picks.
export const openProject = (folder?: string) => send('projectOpen', folder ? { folder } : {});
export const closeProject = () => send('projectClose');
export const buildProject = () => send('projectBuild');
// Opens the publish dialog for it (steam/state.ts).
export const publishProject = () => send('projectPublish');
// Its theme, written to a file the person names: whether the pictures they chose for its components go
// with it is asked first, as when a theme is exported.
export function writeProject() {
  const count = (state.open?.instances ?? []).flatMap(i => i.settings ?? []).filter(st => st.kind === 'picture' && st.value).length;
  if (count && state.project) openDialog({ kind: 'export', theme: state.project.id, pictures: count, fonts: false });
  else send('projectExport', { pictures: false });
}
export function renameProject() {
  const p = state.project;
  if (p) openDialog({ kind: 'name', title: t('dialog.rename_project.title'), value: p.name, action: t('dialog.rename.action'), free: true, run: name => send('projectRename', { name }) });
}
// Asked for from the library. What is open is saved as it is, but can no longer be undone: that is asked.
function projectOfTheme(id: string) {
  if (state.lock) setState({ lock: null });
  const now = state.project;
  if (!now) return newProject('theme', id);
  openDialog({
    kind: 'confirm', title: t('dialog.project_of.title', { name: themeOf(id)?.name ?? '' }), action: t('dialog.project_of.action'),
    body: [t('dialog.project_of.body', { name: now.name })],
    run: () => newProject('theme', id),
  });
}
// The rotation's page sits under the library's too, opened at list `list` (0 the main list, n the
// n-th period), the one in force unless said.
export function openRotation(list = state.lib?.settings.rotation.active ?? 0) {
  setState({ view: 'rotation', tab: 'mine', rotationList: list, hover: null });
}
// The pages of the app bar. A theme open under the library stays open while the settings are
// shown, so coming back finds it as it was, selection and undo included. Choosing the library
// again while on a theme's page goes back to the list, as Windows' settings do.
// Goes to the settings and points out the sound setting that keeps something from being heard. The
// theme open on its page stays open under the library's tab.
export function showSoundSettings(what: Exclude<Reveal, 'switch'>) {
  if (EDITOR) return send('showMain', { what });
  setState({ tab: 'settings', lock: null, hover: null, reveal: { what } });
}

export function setTab(tab: Tab) {
  // The Editor has none of the other pages: they come up in the first window.
  if (EDITOR && tab !== 'mine') return send('showMain', { what: tab });
  // The Feed page, locked by an administrator, opens only once an administrator approves: the
  // native side asks, and this window stays where it is if that is declined (feedGate).
  if (tab === 'feed' && state.tab !== 'feed' && state.env.feedLocked && !state.env.elevated) return send('feedOpen');
  if (tab === 'mine' && state.tab === 'mine' && state.view === 'theme') return leaveTheme();
  if (tab === 'mine' && state.tab === 'mine' && state.view === 'rotation') return setState({ view: 'library', hover: null });
  setState({ tab, hover: null });
}
// The background of a project's picture is what is selected when nothing is.
export function select(inst: string | null, part: string | null = null, also: string[] = []) {
  setState({ sel: { inst: !part && isGround(inst) ? null : inst, part }, also });
}
// While a layer or a slider is dragged, the project comes with each step: the stage shows those, and the page, which
// is drawn whole for each, takes the latest a few times a second. What ends the drag is taken at once.
let steps = 0, later = 0, latest: Project | null = null;
export function duringSteps(on: boolean) {
  steps += on ? 1 : -1;
}
const STEP_MS = 120;
function takeProject(project: Project | null) {
  if (steps && project && state.project?.id === project.id) {
    latest = project;
    later ||= window.setTimeout(() => { later = 0; if (latest) showProject(latest); }, STEP_MS);
    return;
  }
  showProject(project);
}
function showProject(project: Project | null) {
  clearTimeout(later);
  later = 0;
  latest = null;
  if (project) projects.add(project.id);
  const lib = state.lib && installed({ ...state.lib, themes: projectTheme ? [...state.lib.themes, projectTheme] : state.lib.themes });
  // What is selected of its picture may have gone with the edit, or with a step undone.
  const was = state.project?.scene ?? null, now = project?.scene ?? null, at = findLayer(state.sel.inst, now);
  const gone = state.sel.inst === CAMERA ? !now?.camera.motions.length : !!findLayer(state.sel.inst, was) && !at;
  const also = state.also.filter(id => findLayer(id, now));
  const lost = !!at && !!state.sel.part && !effectOf(at.layer, state.sel.part) && !chainOf(at.layer, state.sel.part, now);
  const before = state.project;
  // Its page is shown while there is one.
  setState({
    project, lib, view: project ? 'theme' : 'library', also: gone ? [] : also,
    inGroup: findLayer(state.inGroup, now) ? state.inGroup : null,
    // Filling the picture again, the lowest layer is the background, which is selected when nothing is.
    ...(gone || (at && !state.sel.part && now!.layers[0].id === at.layer.id && at.layer.attributes.full === 'true') ? { sel: { inst: null, part: null } } : lost ? { sel: { inst: state.sel.inst, part: null } } : {}),
    ...(project ? {} : { adding: false, addHover: null, browsing: false, hover: null, stageWhy: '' }),
  });
  keysAt(before, project);
}

// Who waits for the answer to one of the project's messages, by its number; it says then what there is to say.
const answers = new Map<number, (a: ProjectAnswer) => void>();
export const onProjectAnswer = (seq: number, f: (a: ProjectAnswer) => void) => { answers.set(seq, f); };
// Back, as a window's back button, Alt+Left or the mouse's back button go: up one level of where one
// is (a part to its component, a component to the theme's list), out of a theme's page to the
// library, and from the settings or the discover page back to the page left for them. In the Editor, whose
// list is always there, from a component out of the project. Nothing while a dialog or the
// lock-screen preview is over the page: Esc closes those.
export function goBack() {
  if (state.dialogs.length || state.lock || state.setup) return;
  if (state.tab !== 'mine') return setTab('mine');
  if (state.view === 'rotation') return setState({ view: 'library', hover: null });
  if (state.view !== 'theme') return;
  if (state.adding) return setState({ adding: false, addHover: null });
  if (state.browsing) return setState({ browsing: false });
  const { inst, part } = state.sel;
  if (part) return select(inst === 'wallpaper' ? null : inst, null);
  if (state.project) return closeProject();
  if (inst) return select(null);
  leaveTheme();
}

/* --- what shows at once --- */
// The order of the themes and the favourites are shown before the native side has them, so each such change is
// numbered, and what it says comes with the number of the last it had. What it said before it had them all keeps
// those two as they are shown here.
let shown = 0;
const globalShown = (key: string, value: string | boolean) => send('global', { key, value: String(value), shown: ++shown });
function asShown(lib: Library, had: number): Library {
  if (had >= shown || !state.lib) return lib;
  const themes = new Map(lib.themes.map(th => [th.id, th]));
  return {
    ...lib,
    themes: arranged([...themes.keys()], state.lib.themes.map(th => th.id)).map(id => themes.get(id)!),
    settings: { ...lib.settings, favorites: state.lib.settings.favorites.filter(id => themes.has(id)) },
  };
}

/* --- the order of the library --- */
// The themes of `group`, some of the library's, come to be in that order among the places they have.
export function arrangeThemes(group: string[]) {
  const { lib } = state;
  if (!lib) return;
  const themes = new Map(lib.themes.map(th => [th.id, th])), ids = arranged([...themes.keys()], group);
  setState({ lib: { ...lib, themes: ids.map(id => themes.get(id)!) } });
  globalShown('themeOrder', ids.join(','));
}

/* --- favourites --- */
export const isFavorite = (id: string) => !!state.lib?.settings.favorites.includes(id);
export function setFavorite(id: string, on: boolean) {
  const { lib } = state;
  if (lib) {
    const others = lib.settings.favorites.filter(f => f !== id);
    setState({ lib: { ...lib, settings: { ...lib.settings, favorites: on ? [...others, id] : others } } });
  }
  globalShown('favorite.' + id, on);
}
// Themes as they are offered to choose from: the favourites first, each group in the order given.
// `favorites` defaults to the favourites as they are now.
export function favoritesFirst<T extends { id: string }>(themes: T[], favorites = state.lib?.settings.favorites ?? []): T[] {
  return [...themes.filter(t => favorites.includes(t.id)), ...themes.filter(t => !favorites.includes(t.id))];
}

/* --- library actions --- */
export const apply = (id: string, monitor = '') => send('apply', { theme: id, monitor });
// The rotation's lists, each in the order it moves through: 0 the main list, n the n-th time period.
// Themes added go last.
export const rotationKey = (list: number, field: string) => (list === 0 ? `rotation.${field}` : `rotation.period.${list}.${field}`);
export function rotationList(list: number): string[] {
  const r = state.lib?.settings.rotation;
  return !r ? [] : list === 0 ? r.themes : r.periods[list - 1]?.themes ?? [];
}
// Whether there is anything to move through: two themes in the main list, or, while the periods are
// in force, a period with a theme (rotation::Moves). Then the rotation runs, unless a theme no list
// holds was chosen by hand: it is paused until it is resumed or a listed theme is chosen.
export const canRotate = (r: Rotation) => r.themes.length >= 2 || (r.periodsOn && r.periods.some(p => p.themes.length > 0));
export const paused = (r: Rotation) => !r.on && canRotate(r);
// A period as the page names it: 08:00–18:00, 22:00–次日 06:00, 18:00–24:00; a whole day as 全天 when
// it begins at midnight, else as 24 hours from its start.
export function periodLabel(p: RotationPeriod) {
  if (p.start === p.end) return p.start === '00:00' ? t('library.rotation.all_day') : t('library.rotation.day_from', { time: p.start });
  if (p.end === '00:00') return `${p.start}–24:00`;
  return p.end < p.start ? `${p.start}–${t('library.rotation.next_day', { time: p.end })}` : `${p.start}–${p.end}`;
}
// The name of list `n`: a period's time, else 其余时间 beside periods in force, else 全天.
export function listName(n: number) {
  const r = state.lib?.settings.rotation;
  const p = n > 0 ? r?.periods[n - 1] : undefined;
  return p ? periodLabel(p) : t(r?.periodsOn && r.periods.length ? 'library.rotation.rest' : 'library.rotation.all_day');
}
// Whether any list in force holds the theme: chosen by hand, it is shown until the rotation's next move.
export function inAnyList(id: string) {
  const r = state.lib?.settings.rotation;
  return !!r && (r.themes.includes(id) || (r.periodsOn && r.periods.some(p => p.themes.includes(id))));
}
// The themes of list `n` as the page shows them. With nothing to move through, the main list is the
// theme in use alone, and so is an empty main list while it holds the time: adding to it starts from
// that theme.
export function listShown(n: number): string[] {
  const r = state.lib?.settings.rotation;
  const current = state.lib?.current ?? '';
  if (!r) return [];
  if (n === 0 && current && r.themes.length < 2 && (!canRotate(r) || (r.on && r.active === 0 && !r.themes.length))) return [current];
  return rotationList(n);
}
// After a list or the periods change: the rotation starts once there is something to move through,
// and stops once there is not, what it had got to staying on the logon screen. Stopping is said
// before the change and starting after it, so the native side judges each against the lists it
// applies to.
function changeLists(after: Rotation, change: () => void) {
  const r = state.lib?.settings.rotation;
  if (!r) return;
  const before = canRotate(r), now = canRotate(after);
  if (before && !now && r.on) global('rotation.on', false);
  change();
  if (!before && now) global('rotation.on', true);
}
const withList = (r: Rotation, n: number, ids: string[]): Rotation =>
  n === 0 ? { ...r, themes: ids } : { ...r, periods: r.periods.map((p, i) => (i === n - 1 ? { ...p, themes: ids } : p)) };
export const setList = (list: number, ids: string[]) => global(rotationKey(list, 'themes'), ids.join(','));
export function addToList(list: number, ids: string[]) {
  const r = state.lib?.settings.rotation;
  if (!r) return;
  const now = listShown(list);
  const next = [...now, ...ids.filter(id => !now.includes(id))];
  if (next.join(',') !== rotationList(list).join(',')) changeLists(withList(r, list, next), () => setList(list, next));
}
export function removeFromList(list: number, id: string) {
  const r = state.lib?.settings.rotation;
  if (!r) return;
  const left = rotationList(list).filter(t => t !== id);
  const after = withList(r, list, left);
  changeLists(after, () => setList(list, left));
  // Stopped with one theme left: that theme is what the logon screen shows.
  if (r.on && !canRotate(after) && left.length === 1 && state.lib!.current !== left[0]) apply(left[0]);
}
// Takes period `list` away.
export function removePeriod(list: number) {
  const r = state.lib?.settings.rotation;
  if (!r) return;
  changeLists({ ...r, periods: r.periods.filter((_, i) => i !== list - 1) }, () => global(rotationKey(list, 'remove'), ''));
}
// Puts the time periods in force or out of it; they are kept either way.
export function setPeriodsOn(on: boolean) {
  const r = state.lib?.settings.rotation;
  if (r) changeLists({ ...r, periodsOn: on }, () => global('rotation.periods', on));
}
// A new period begins where the last one ends (in the evening when it is the first) and lasts half a
// day, so two make a day and a night; adding one puts the periods in force. Returns its number. Until
// it has a theme it holds no time.
export function addPeriod() {
  const r = state.lib?.settings.rotation;
  if (!r) return 0;
  const last = r.periods[r.periods.length - 1];
  const start = last ? last.end : '18:00';
  const m = (Number(start.slice(0, 2)) * 60 + Number(start.slice(3, 5)) + 720) % 1440;
  global('rotation.period.add', `${start}-${String(Math.floor(m / 60)).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`);
  if (!r.periodsOn) setPeriodsOn(true);
  return r.periods.length + 1;
}
// The main list as a theme's menu offers it: nothing is in it while it has nothing to move through.
export const inRotation = (id: string) => !!state.lib && canRotate(state.lib.settings.rotation) && rotationList(0).includes(id);
export const addToRotation = (ids: string[]) => addToList(0, ids);
export const removeFromRotation = (id: string) => removeFromList(0, id);
export function applyFlow(id: string) {
  // Chosen by hand, a theme no list of the rotation holds pauses it (app/src/library.cpp Apply).
  const r = state.lib?.settings.rotation;
  if (r?.on && canRotate(r) && !inAnyList(id) && !perMonitor()) toast(t('msg.rotation_stopped'));
  if (!perMonitor()) apply(id);
  else openDialog({ kind: 'monitor', theme: id });
}
export function copyFlow(id: string) {
  const th = themeOf(id);
  if (th) openDialog({ kind: 'name', title: t('dialog.copy.title'), value: t('theme.copy_name', { name: th.name }), action: t('dialog.copy.action'), run: name => send('copy', { theme: id, name }) });
}
export function renameFlow(id: string) {
  const th = themeOf(id);
  if (th) openDialog({ kind: 'name', title: t('dialog.rename.title'), value: th.name, action: t('dialog.rename.action'), run: name => send('rename', { theme: id, name }) });
}
export function creditFlow(id: string) {
  if (themeOf(id)) openDialog({ kind: 'credit', theme: id });
}
export function resetFlow(id: string) {
  const th = themeOf(id);
  if (!th) return;
  const others = byOthers(th);
  openDialog({
    kind: 'confirm', title: t(others ? 'theme.restore' : 'dialog.reset.title'), action: t(others ? 'dialog.restore.action' : 'dialog.reset.action'),
    body: [t('dialog.reset.body', { name: th.name })],
    run: () => {
      if (state.open?.id === id) send('reset', { seq: ++pv.seq });
      else { send('open', { theme: id }); send('reset'); send('close'); }
    },
  });
}
export function deleteFlow(id: string) {
  const th = themeOf(id);
  if (!th) return;
  openDialog({
    kind: 'confirm', title: t('dialog.delete.title', { name: th.name }), action: t('dialog.delete.action'), elevated: true,
    // A plugin's theme takes its plugin with it.
    body: [th.plugin ? t('dialog.delete.body.plugin', { plugin: th.wallpaper }) : t('dialog.delete.body'), ...(usedOn(id).length ? [t('dialog.delete.in_use')] : [])],
    run: () => {
      if (state.view === 'theme' && state.open?.id === id) setState({ view: 'library' });
      send('remove', { theme: id });
    },
  });
}
// Uninstalling a plugin from the settings page's list. Bound to a theme, it goes with that theme, as
// deleting the theme takes it, and that is what is asked; one without a theme is asked about alone.
export function removePluginFlow(id: string) {
  const plugin = state.lib?.plugins.find(p => p.id === id);
  if (!plugin) return;
  const theme = plugin.themes.find(th => themeOf(th));
  if (theme) return deleteFlow(theme);
  openDialog({
    kind: 'confirm', title: t('dialog.remove_plugin.title', { name: plugin.name }), action: t('dialog.remove_plugin.action'), elevated: true,
    body: [t('dialog.remove_plugin.body')],
    run: () => send('removePlugin', { id }),
  });
}
// Removing a font file from the library. One that themes show is said first, with the themes that
// show it, as they will show the default font instead; one that no theme shows goes at once, after
// the administrator's prompt.
export function removeFontFlow(id: string) {
  const font = state.lib?.fontFiles.find(f => f.id === id);
  if (!font) return;
  const remove = () => send('removeFont', { id });
  const users = font.users.map(u => themeOf(u)?.name).filter((n): n is string => !!n);
  if (!users.length) return remove();
  openDialog({
    kind: 'confirm', title: t('dialog.remove_font.title', { name: font.family }), action: t('dialog.delete.action'), elevated: true,
    body: [tn('dialog.remove_font.body', users.length, { names: list(users) }), t('dialog.remove_font.detail')],
    run: remove,
  });
}
export const global = (key: string, value: string | number | boolean) => send('global', { key, value: String(value) });

/* --- the Feed page --- */
// What the Feed page's list chooses for the components that no theme holds; not a theme's id.
export const FEED_OTHER = 'other';
// The theme chosen in the library: the one in use, or the main display's with a theme for each display.
export function libraryTheme() {
  return perMonitor() ? screenTheme(mainMonitor().key) : state.lib?.current ?? '';
}
// The component's card on the Feed page, from a theme's page: that theme is chosen in the page's
// list, and the theme stays open under the library.
export function openFeed(component: string) {
  if (EDITOR) return send('showMain', { what: state.open ? `feed:${component}:${state.open.id}` : 'feed' });
  setTab('feed');
  setState({ feedFocus: { component }, ...(state.open ? { feedTheme: state.open.id } : {}) });
}
// Writes one module's value of a component's data, or with null removes it; the card shows it at once
// and the native side says what the service kept.
export function writeFeed(component: string, key: string, value: FeedValue | null) {
  const feed = state.feed;
  if (feed) {
    const cards = feed.cards.map(c => {
      if (c.component !== component) return c;
      const values = { ...(c.values ?? {}) };
      if (value === null) delete values[key];
      else values[key] = value;
      return { ...c, values };
    });
    setState({ feed: { ...feed, cards } });
  }
  send('feedWrite', { component, key, value });
}
// The language the app is shown in; empty to follow Windows. The native side stores it and says
// everything again in it.
export const setLanguage = (tag: string) => send('language', { tag });
// The project's pages and the licences, by name (app/src/host.cpp opens them). `update` and
// `updatePage` are the newer version's setup program and release page, where the check found them;
// `discover` is the page the Discover page's button opens without Steam, and `notice` the title bar's notice's,
// both as discover.json names them.
export const openLink = (to: 'home' | 'issues' | 'releases' | 'update' | 'updatePage' | 'license' | 'notices' | 'geonames' | 'graphics' | 'discover' | 'notice' | 'tutorials') => send('link', { to });
// The check for a newer version, on or off; turned on, it asks now.
export const setCheckUpdates = (on: boolean) => send('checkUpdates', { on });
// Closes the title bar's notice, for as many days as it says.
export const closeNotice = () => send('closeNotice');
// Wallpaper Engine's video wallpapers, looked for afresh each time they are shown: as new themes,
// or with `wallpaper` one as the open theme's wallpaper.
export function workshopFlow(wallpaper: boolean) {
  send('workshop');
  openDialog({ kind: 'workshop', wallpaper });
}
// Bringing something in: first what it is (dialogs/Import.tsx), then, for a new theme from a file, the file dialog for that
// kind (app/src/importable.h).
export const importFlow = () => openDialog({ kind: 'import' });
export const importKind = (kind: ImportKind) => send('import', { kind });

// A web wallpaper from a folder the person picks (app/src/host.cpp ImportWebFolder), as a new theme
// that takes clicks on the logon screen when `interactive`.
export const importWebFolder = (interactive: boolean) => send('importWeb', { interactive });

/* --- the switch --- */
// The other programs drawing the logon screen that are on now, by name.
export const othersOn = () => state.env.others.filter(o => o.on).map(o => o.name);
// Switching on switches the others off, so that is asked first.
export function switchOn() {
  const names = list(othersOn());
  if (!names) return send('switch', { on: true });
  openDialog({
    kind: 'confirm', title: t('settings.enable'), action: t('library.turn_on'), elevated: true,
    body: [t('dialog.switch_on.body', { names }), t('dialog.switch_on.detail', { names })],
    run: () => send('switch', { on: true }),
  });
}

/* --- what the native side says --- */
function receive(m: FromNative) {
  switch (m.type) {
    case 'environment': {
      const { type: _type, ...env } = m;
      // The language first, so that everything drawn for this environment is in it. The pictures
      // are drawn again too: what a component shows when nothing is there (a sample song) is in it.
      const relanguaged = !!state.env.lang && env.lang !== state.env.lang;
      // A display plugged in or taken away, moved or resized while the window is open: every picture
      // is shaped by the displays, so all of them are fetched again.
      const redisplayed = !!state.env.lang && JSON.stringify(env.monitors) !== JSON.stringify(state.env.monitors);
      setLang(env.lang);
      // Once shown, the wizard stays until it is left from its last page, which needs AnimeLogon on.
      const setup = state.setup || env.setupPending;
      setState(relanguaged || redisplayed ? { env, setup, tick: state.tick + 1 } : { env, setup });
      if ((relanguaged || redisplayed) && state.view === 'theme' && state.open) requestPreviewAgain();
      break;
    }
    case 'state': {
      // The Editor: another project's theme, whose page starts afresh (App.tsx).
      const other = EDITOR && m.open?.id !== state.open?.id;
      if (other) resetPreview();
      const patch: Partial<State> = { lib: asShown(installed(m.library), m.shown), open: m.open, clock: m.clock };
      if (state.view === 'theme' && !m.open) patch.view = 'library';
      const inst = state.sel.inst;
      const there = (o: OpenTheme) => inst === THEME_SETTINGS || (inst === 'wallpaper' ? !!o.wallpaper.scene : o.stack.some(i => i.id === inst) || !!findLayer(inst) || (inst === CAMERA && !!state.project?.scene?.camera.motions.length));
      if (other || (inst && m.open && !there(m.open))) patch.sel = { inst: null, part: null };
      // A page the theme no longer has anything on (its plugin updated, say): back to the lock screen.
      if (state.themePage !== 'lock' && !pagesOf(m.open).includes(state.themePage)) {
        patch.themePage = 'lock';
        patch.sel = { inst: null, part: null };
      }
      setState(patch);
      break;
    }
    case 'preview': onPreview(m); break;
    case 'snapshot': void onSnapshot(m); break;
    case 'toast': toast(m.text, m.action); break;
    case 'diagnostics': setState({ diagnosing: m.busy }); break;
    case 'problem': openDialog({ kind: 'problem', text: m.text, title: m.title }); break;
    case 'busy': setState({ busy: m.label ? { label: m.label, percent: m.percent ?? 0, cancellable: m.cancellable ?? true } : null }); break;
    case 'added': setState({ sel: { inst: m.instance, part: null } }); placeDropped(m.instance); void placeUnder(m.instance); break;
    case 'partAdded': setState({ sel: { inst: 'wallpaper', part: m.instance } }); break;
    case 'navigate': resetPreview(); setState({ view: 'theme', tab: 'mine', sel: { inst: null, part: null }, themePage: 'lock' }); break;
    case 'show': show(m.what); break;
    case 'edit': projectOfTheme(m.theme); break;
    // The order it came to shows at once; the state that follows says where each may go now.
    case 'moved': {
      const open = state.open, byId = new Map(open?.stack.map(i => [i.id, i]));
      const stack = m.stack.map(id => byId.get(id)).filter((i): i is StackItem => !!i);
      setState({ moved: m.seq, ...(open && stack.length === open.stack.length ? { open: { ...open, stack } } : {}) });
      break;
    }
    case 'project': takeProject(m.project); break;
    case 'projectRecent': setState({ recent: m.projects }); break;
    case 'projectCatalog': setCatalog(m); break;
    case 'effectThumb': thumbMade(m); break;
    case 'presets': setPresets(m); break;
    case 'presetAnswer': presetAnswered(m); break;
    case 'presetPictures': setPresetPictures(m); break;
    case 'projectHit': setHit(m); break;
    case 'projectWeights': setWeights(m); break;
    case 'projectOffsets': setOffsets(m); break;
    case 'projectEyes': setEyesFound(m); break;
    case 'projectEyesReach': setEyesReach(m); break;
    case 'projectArea': setArea(m); break;
    case 'projectStage': setState({ stageWhy: m.why }); break;
    case 'projectTry': previewTook(m.settings); break;
    case 'projectAnswer': {
      // What ended a drag without changing more than its last step did sends no project: the latest is taken now, so
      // that whoever waited for the answer has the scene as it is.
      if (!steps && latest) showProject(latest);
      const waits = answers.get(m.seq);
      answers.delete(m.seq);
      if (waits) {
        waits(m);
        break;
      }
      if (m.why) openDialog({ kind: 'problem', text: m.why });
      else if (m.ok && m.op === 'projectBuild') toast(t('project.built', { name: state.project?.name ?? '' }), { label: t('project.built.show'), op: 'showMain', args: { what: 'library' } });
      else if (m.ok && m.op === 'projectExport') toast(t('project.written', { name: state.project?.name ?? '' }));
      break;
    }
    case 'pluginWarning': openOnlyDialog({ kind: 'pluginWarning', plugins: m.plugins }); break;
    case 'capabilities': openOnlyDialog({ kind: 'capabilities', what: m.what, count: m.count, components: m.components }); break;
    case 'replaceTheme': openOnlyDialog({ kind: 'replaceTheme', name: m.name }); break;
    case 'export': openDialog({ kind: 'export', theme: m.theme, pictures: m.pictures, fonts: m.fonts }); break;
    case 'workshop': {
      const { type: _type, ...found } = m;
      setState({ workshop: found });
      break;
    }
    case 'feed': {
      const { type: _type, ...feed } = m;
      setState({ feed });
      break;
    }
    case 'feedGate': if (m.opened) setState({ tab: 'feed', hover: null }); break;
    case 'closing':
      // The window waits for this before it closes (app/src/host.cpp WM_CLOSE). The field being typed
      // in writes when it is left, as each field does; the Feed page's fields also write what waits for
      // a pause. Their writes go before the answer, and the native side takes the page's messages in order.
      (document.activeElement as HTMLElement | null)?.blur?.();
      flushDrafts();
      send('canClose');
      break;
    case 'componentLog': {
      const { type: _type, ...log } = m;
      setState({ componentLog: log });
      break;
    }
  }
}

// The icon in the system tray asked for something that needs this window (app/src/tray.h): the
// switch that turns AnimeLogon on and off, which needs an administrator, pointed out on the
// settings page; or the lock-screen preview of what the main display shows. Or a theme package was
// opened (a double click on an .altheme file), which is imported as from the library: the library.
// Or plugins were opened (.alplugin), which are installed from the settings page and listed there.
// Or a component package was (.alcomp), which is imported into the component library: there.
// While the setup wizard is up, the window coming forward is all: switching on is what it is for.
// Or the Editor sends the person to something that is this window's: a component's data, the
// component library, a sound setting, the library, a theme's page.
function show(what: string) {
  if (state.setup) return;
  const [page, component, theme] = what.split(':');
  if (page === 'feed') {
    setTab('feed');
    // A project is no theme of this list: the component's card is at a theme that holds it, if any does.
    const at = themeOf(theme) ? theme : state.lib?.components.find(c => c.id === component)?.users[0] ?? FEED_OTHER;
    if (component) setState({ feedFocus: { component }, feedTheme: at });
    return;
  }
  if (page === 'theme') {
    setState({ lock: null, hover: null });
    if (themeOf(component)) openTheme(component);
    return;
  }
  if (what === 'sound' || what === 'video-sound' || what === 'greeting-sound') return showSoundSettings(what);
  if (what === 'components') return setTab('components');
  if (what === 'library') {
    // A theme left open under the settings is closed too, or the library's tab would show its page.
    if (state.view === 'theme') leaveTheme();
    setState({ tab: 'mine', lock: null, hover: null });
  } else if (what === 'switch' || what === 'plugins') {
    setState({ tab: 'settings', lock: null, hover: null, reveal: { what } });
  } else if (what === 'lock' && state.lib) {
    const theme = state.lib.settings.monitorMode === 'per-monitor' ? screenTheme(mainMonitor().key) : state.lib.current;
    if (theme) setState({ lock: { theme } });
  }
}
listen(receive);

// Windows' animation effects switched while the window is open: the page draws itself again at
// once, so videos and scenes stop or start, and an open theme's picture is asked for again, since
// the native side draws it with or without the wallpaper as the page plays it or not (preview.ts).
onCalmChange(() => {
  setState({});
  if (state.view === 'theme' && state.open) requestPreviewAgain();
});

// Pictures with a clock change every minute.
let shownMinute = new Date().getMinutes();
setInterval(() => {
  const minute = new Date().getMinutes();
  if (minute === shownMinute) return;
  shownMinute = minute;
  setState({ tick: state.tick + 1 });
  if (state.view === 'theme' && state.open) requestPreviewAgain();
  else if (state.lib) send('refresh');
}, 1000);

export function start() {
  send('ready');
}
