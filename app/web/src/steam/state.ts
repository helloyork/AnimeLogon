// The Steam Workshop as the page knows it, in the Steam edition only (environment `steam`): Steam's
// state, the discover page's filters and results, the item open beside them, and the items the
// person subscribes to as the library shows them. The native side asks animelogon-steam.exe
// (app/src/host_steam.cpp) and answers with the messages below; this module listens for them
// itself, apart from store.ts, and is read with useSteam.
import { useSyncExternalStore } from 'react';
import { listen, send } from '../native';
import { getState, openDialog, publishProject, setTab, toast } from '../store';
import { list, t } from '../i18n';
import type { Kind, OwnItem, PublishForm } from './publish';
import { TAGS } from './tags';
import { withRating } from './wall';

// What Steam is, as the helper last said: ok, not_running, missing_dll, no_appid, init_failed, or
// the helper's own helper_failed (it could not be started) and helper_exited.
export interface SteamStatus {
  steam: string;
  message: string;
  loggedOn: boolean;
  ownsApp: boolean;
  appid: number;
}

// An item as Steam's servers describe it (steam/PROTOCOL.md "Item").
export interface WorkshopEntry {
  id: string;
  title: string;
  description: string;
  owner: string;
  author: string;       // the name Steam shows for the owner; empty until Steam said (authorOf)
  preview: string;
  tags: string[];
  descriptors: string[];
  rating: string;       // the age rating the helper gives it: Everyone, Questionable or Mature
  votesUp: number;
  votesDown: number;
  score: number;
  subscriptions: number;
  favorites: number;
  fileSize: number;
  timeCreated: number;
  timeUpdated: number;
  subscribed: boolean;
  installed: boolean;
  previews?: { url: string; type: string; name: string }[];
}

// What the library shows of an item subscribed to (app/src/steam_workshop.h State).
export type ShelfState = 'downloading' | 'notDownloaded' | 'unreadable' | 'notInstalled' | 'installed' | 'update' | 'unsubscribed';

export interface ShelfItem {
  id: string;
  kind: Kind;
  title: string;
  preview: string;
  state: ShelfState;
  problem: string;      // why it is unreadable, could not be downloaded or installed; or empty
  theme: string;        // the theme installed from it, or empty
  component: string;    // the component installed from it, or empty
  subscribed: boolean;
  size: number;
  timeUpdated: number;
  progress?: { done: number; total: number };
  descriptors: string[];
  rating: string;       // as WorkshopEntry's, or empty when Steam's servers did not say
}

export interface Shelf {
  source: 'steam' | 'folders';  // the helper's word, or a look in Steam's download folders without it
  steam: string;
  items: ShelfItem[];
}

export type Sort = 'trend' | 'recent' | 'subscribed' | 'rating';
// The time range of what is popular, in days; 0 for all time.
export type Days = 1 | 7 | 30 | 90 | 365 | 0;
// How the results are laid out: each preview in its own proportions, or all of them square.
export type Layout = 'wall' | 'squares';

// One account's items rather than everyone's, which Steam neither searches nor puts in another order:
// the person's favourites, or what an author published.
export type Scope = { list: 'favorites' } | { list: 'author'; owner: string; name: string };

export interface Filters {
  scope: Scope | null;
  text: string;
  kind: Kind;
  sort: Sort;
  days: Days;
  category: string;    // of components: a tag of TAGS.category, or empty
  type: string;        // a tag of TAGS.type, or empty for any
  genre: string;       // a tag of TAGS.genre, or empty
  resolution: string;  // a tag of TAGS.resolution, or empty
  sound: boolean;
  components: boolean;
  custom: boolean;     // with components of its own
  ratings: string[];   // the age ratings shown: any of TAGS.rating, at least one
}

export const DEFAULT_FILTERS: Filters = {
  scope: null, text: '', kind: 'theme', sort: 'trend', days: 7, category: '', type: '', genre: '', resolution: '', sound: false, components: false, custom: false, ratings: ['Everyone'],
};

export interface Results {
  seq: number;           // the query these are the answer to; 0 before the first
  items: WorkshopEntry[];
  total: number;
  hidden: number;        // left out for their rating (none, or a content descriptor), over every page so far
  next: number | null;   // the page to ask for next
  loading: boolean;
  error: { code: string; message: string } | null;
}

// The items the account published, as Steam last described them.
export interface Own {
  asking: boolean;      // asked again: what is here may have changed
  error: { code: string; message: string } | null;  // of the last answer
  items: OwnItem[] | null;  // null until Steam said
  components: string[];     // the components of this library that can be published
}

// The theme or component in the publish dialog (PublishDialog.tsx), or an item whose details are changed there.
export interface Publishing {
  kind: Kind;
  source: string;     // the theme, component or project; empty for an item's details
  description: string;  // what a component says it is
  name: string;
  pictures: number;   // how many pictures the person chose for its components
  item: string;       // the item it was published as, as this computer remembers, or empty; the item whose details they are
  copied?: boolean;   // `item` is only what the project's folder says (publish.ts startForm)
  // Its preview picture without the person's pictures and with them, once drawn; `error` when it could not be.
  covers: [Cover?, Cover?];
  picture: number;    // the author's own picture for it, a number that changes with it; 0 for none
}
export interface Cover { rev: number; error: string }

export interface SteamState {
  status: SteamStatus | null;
  filters: Filters;
  layout: Layout;
  // The person said they are old enough for mature items: asked once (dialogs/Age.tsx).
  adult: boolean;
  authors: Record<string, string>;  // names Steam said after the items they belong to, by owner
  results: Results;
  chosen: string | null;            // the item open beside the results
  details: Record<string, WorkshopEntry>;
  subscribing: Record<string, boolean>;
  votes: Record<string, 'up' | 'down' | ''>;  // the person's, by item, of those Steam was asked about
  favorites: string[] | null;       // null until Steam said
  asking: Record<string, boolean>;  // items whose vote or favourite is on its way to Steam
  progress: Record<string, { done: number; total: number }>;
  shelf: Shelf | null;
  libraryTab: 'themes' | 'workshop';
  picked: string[];                 // items chosen in the library to install
  leaving: string[] | null;         // items chosen there to unsubscribe from; null when not choosing
  own: Own;
  deleting: Record<string, boolean>;
  editorTab: 'projects' | 'published';
  component: string;                // one of the library's to show as the component library opens
  publish: Publishing | null;
}

// The layout chosen and that the person is old enough stay, in the page's own storage.
const LAYOUT = 'discover.layout', ADULT = 'discover.adult';
function saved(key: string) {
  try {
    return localStorage.getItem(key);
  } catch {
    return null;
  }
}
function save(key: string, value: string) {
  try {
    localStorage.setItem(key, value);
  } catch { /* holds while the window is open */ }
}

let state: SteamState = {
  status: null,
  filters: DEFAULT_FILTERS,
  layout: saved(LAYOUT) === 'squares' ? 'squares' : 'wall',
  adult: saved(ADULT) === '1',
  authors: {},
  results: { seq: 0, items: [], total: 0, hidden: 0, next: null, loading: false, error: null },
  chosen: null,
  details: {},
  subscribing: {},
  votes: {},
  favorites: null,
  asking: {},
  progress: {},
  shelf: null,
  libraryTab: 'themes',
  picked: [],
  leaving: null,
  own: { asking: false, error: null, items: null, components: [] },
  deleting: {},
  editorTab: 'projects',
  component: '',
  publish: null,
};
const listeners = new Set<() => void>();
const set = (patch: Partial<SteamState>) => {
  state = { ...state, ...patch };
  for (const f of listeners) f();
};
const subscribe = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const getSteam = () => state;
export const useSteam = () => useSyncExternalStore(subscribe, getSteam);

// Steam can be used: running, signed in, and the account owns AnimeLogon.
export const steamReady = (s: SteamStatus | null) => !!s && s.steam === 'ok' && s.loggedOn && s.ownsApp;

/* --- asking --- */
export const askStatus = () => send('steamStatus');
export const askShelf = () => send('steamItems');

const PER_PAGE = 50;
let seq = 0;
// Pages fetched one after another because the one before showed nothing (all hidden).
let emptyRun = 0;

function query(page: number) {
  const f = state.filters;
  const required = f.kind === 'component' ? ['Component', f.category].filter(Boolean) : ['Theme', f.type, f.genre, f.resolution, f.sound ? 'Sound' : '', f.components ? 'Components' : '', f.custom ? 'Custom components' : ''].filter(Boolean);
  const scope = f.scope && { list: f.scope.list, owner: f.scope.list === 'author' ? f.scope.owner : undefined };
  // Popular over all time is the most subscribed: Steam ranks by trend over a number of days only.
  const sort: Sort = f.sort === 'trend' && f.days === 0 ? 'subscribed' : f.sort;
  send('steamQuery', {
    seq: state.results.seq, sort, trendDays: f.days || 7, text: f.text.trim(), requiredTags: required,
    matchAnyTag: false, ratings: f.ratings, page, perPage: PER_PAGE, ...scope,
  });
}

// The first page for the filters as they are now; what was shown before goes.
export function search() {
  emptyRun = 0;
  set({ results: { seq: ++seq, items: [], total: 0, hidden: 0, next: null, loading: true, error: null } });
  query(1);
}

export function loadMore() {
  const r = state.results;
  if (r.loading || r.next == null || r.error) return;
  set({ results: { ...r, loading: true } });
  query(r.next);
}

let typing = 0;
// New filters search again: at once, or a moment after the last key for the words typed.
export function setFilters(patch: Partial<Filters>) {
  set({ filters: { ...state.filters, ...patch } });
  clearTimeout(typing);
  if ('text' in patch && Object.keys(patch).length === 1) typing = window.setTimeout(search, 350);
  else search();
}
// Every filter off, the words typed and the order aside; the age ratings go back to Everyone with them.
export function clearFilters(words = false) {
  const { text, kind, sort, days } = state.filters;
  set({ filters: { ...DEFAULT_FILTERS, kind, sort, days, text: words ? '' : text } });
  search();
}
// How many filters are on, the words typed aside.
export const filtersOn = (f: Filters) =>
  [f.scope?.list === 'favorites', f.category, f.type, f.genre, f.resolution, f.sound, f.components, f.custom, f.ratings.join() !== 'Everyone'].filter(Boolean).length;

// One account's items, or everyone's again. Words typed for everyone's do not go with it.
export function setScope(scope: Scope | null) {
  if (scope?.list === 'author') set({ chosen: null });
  setFilters({ scope, text: scope ? '' : state.filters.text });
}

// Themes or components: the filters of the one say nothing of the other, but for the age ratings.
export function setKind(kind: Kind) {
  if (kind === state.filters.kind) return;
  const { scope, text, sort, days, ratings } = state.filters;
  set({ chosen: null });
  setFilters({ ...DEFAULT_FILTERS, scope, kind, text, sort, days, ratings });
}
// The discover page, from a library that has none of them yet.
export function browse(kind: Kind) {
  setKind(kind);
  setTab('discover');
}

// An age rating, shown or not. Mature ones only once the person said they are old enough (dialogs/Age.tsx).
export function setRating(rating: string, on: boolean) {
  if (rating === 'Mature' && on && !state.adult) openDialog({ kind: 'age' });
  else setFilters({ ratings: withRating(TAGS.rating, state.filters.ratings, rating, on) });
}
export function saidAdult() {
  set({ adult: true });
  save(ADULT, '1');
  setRating('Mature', true);
}

export function setLayout(layout: Layout) {
  set({ layout });
  save(LAYOUT, layout);
}

export const authorOf = (i: Pick<WorkshopEntry, 'author' | 'owner'>) => i.author || state.authors[i.owner] || '';

export function choose(id: string | null) {
  set({ chosen: id });
  if (!id) return;
  send('steamDetails', { itemId: id });
  if (!(id in state.votes)) send('steamVoted', { itemId: id });
  if (!state.favorites) send('steamFavorites');
}
// The person's vote, in place of an earlier one; Steam takes none back.
export function vote(id: string, up: boolean) {
  if (state.asking[id] || state.votes[id] === (up ? 'up' : 'down')) return;
  set({ asking: { ...state.asking, [id]: true } });
  send('steamVote', { itemId: id, up });
}
export function favorite(id: string, on: boolean) {
  if (state.asking[id]) return;
  set({ asking: { ...state.asking, [id]: true } });
  send('steamFavorite', { itemId: id, on });
}

export function subscribeTo(id: string, on: boolean) {
  set({ subscribing: { ...state.subscribing, [id]: true } });
  send('steamSubscribe', { itemId: id, on });
}
export const download = (id: string) => send('steamDownload', { itemId: id });
export const install = (ids: string[]) => {
  if (!ids.length) return;
  set({ picked: state.picked.filter(id => !ids.includes(id)) });
  send('steamInstall', { items: ids });
};
// Installs items of one kind, asking first.
export function installFlow(chosen: ShelfItem[]) {
  if (!chosen.length) return;
  const component = chosen[0].kind === 'component';
  const updates = chosen.filter(i => i.state === 'update').length;
  openDialog({
    kind: 'confirm',
    title: chosen.length === 1 ? t(updates ? 'dialog.steam_install.title_update' : 'dialog.steam_install.title', { name: chosen[0].title || chosen[0].id })
      : t(component ? 'dialog.steam_install.title_components' : 'dialog.steam_install.title_n', { n: chosen.length }),
    body: chosen.length > 1 ? [list(chosen.map(i => i.title || i.id))] : [],
    action: t(updates === chosen.length ? 'dialog.steam_install.update' : 'dialog.steam_install.action'),
    elevated: true,
    run: () => install(chosen.map(i => i.id)),
  });
}
// The component library, at a component of it.
export function showComponent(component: string) {
  set({ component });
  setTab('components');
}
export const shownComponent = () => { if (state.component) set({ component: '' }); };
export const openInSteam = (what: 'workshop' | 'item' | 'agreement' | 'rules' | 'steam', itemId?: string) => send('steamOpen', { what, itemId });

export const setLibraryTab = (libraryTab: SteamState['libraryTab']) => {
  set({ libraryTab });
  if (libraryTab === 'workshop') askShelf();
};
export function togglePick(id: string) {
  set({ picked: state.picked.includes(id) ? state.picked.filter(x => x !== id) : [...state.picked, id] });
}
export const setPicked = (picked: string[]) => set({ picked });
export const setLeaving = (leaving: string[] | null) => set({ leaving });
// Unsubscribes from what was chosen, asking first; what is installed stays.
export function unsubscribeFlow(chosen: ShelfItem[]) {
  if (!chosen.length) return;
  openDialog({
    kind: 'confirm',
    title: chosen.length === 1 ? t('dialog.unsubscribe.title', { name: chosen[0].title || chosen[0].id }) : t('dialog.unsubscribe.title_n', { n: chosen.length }),
    body: [...(chosen.length > 1 ? [list(chosen.map(i => i.title || i.id))] : []), t('dialog.unsubscribe.body')],
    action: t('discover.unsubscribe'),
    run: () => {
      set({ leaving: null });
      for (const i of chosen) subscribeTo(i.id, false);
    },
  });
}

/* --- publishing --- */
// What was filled in for a theme, component or project whose upload was started, or with '' for an item's details, until Steam
// has it or the person gives up: an upload that fails opens the dialog with it again.
const filled = new Map<string, { form: PublishForm; error: string }>();

// `item`: the one of its items to update, when it was published as several.
export const openPublish = (kind: Kind, source: string, item?: string) => send('steamPublishOpen', { [kind]: source, itemId: item });
export const openDetails = (item: string) => send('steamDetailsOpen', { itemId: item });
export function askOwn() {
  set({ own: { ...state.own, asking: true } });
  send('steamOwn');
}
export const setEditorTab = (editorTab: SteamState['editorTab']) => set({ editorTab });
// Asked first: an item deleted does not come back.
export function deleteFlow(item: OwnItem) {
  openDialog({
    kind: 'confirm', title: t('published.delete.title', { name: item.title }), action: t('published.delete.action'),
    body: [t('published.delete.body')],
    run: () => {
      set({ deleting: { ...state.deleting, [item.id]: true } });
      send('steamDelete', { itemId: item.id });
    },
  });
}
function setCover(pictures: boolean, cover?: Cover) {
  const p = state.publish;
  if (!p) return;
  const covers: Publishing['covers'] = [...p.covers];
  covers[pictures ? 1 : 0] = cover;
  set({ publish: { ...p, covers } });
}
export function askCover(pictures: boolean) {
  setCover(pictures);
  send('steamPublishCover', { pictures });
}
export const pickPreview = () => send('steamPublishPicture');
export function closePublish() {
  if (state.publish) filled.delete(state.publish.source);
  set({ publish: null });
  send('steamPublishClose');
}
export function publish(source: string, form: PublishForm) {
  filled.set(source, { form, error: '' });
  set({ publish: null });
  send('steamPublish', { source, ...form, changeNote: form.item ? form.changeNote : '' });
}

/* --- what the native side says --- */
type SteamMessage =
  | ({ type: 'steamStatus' } & SteamStatus)
  | { type: 'steamQuery'; seq: number; ok: boolean; error: string; message: string; total?: number; hidden?: number; next?: number | string | null; items?: WorkshopEntry[] }
  | { type: 'steamDetails'; itemId: string; ok: boolean; error: string; message: string; item?: WorkshopEntry }
  | { type: 'steamSubscribe'; itemId: string; on: boolean; ok: boolean; error: string; message: string }
  | { type: 'steamVote' | 'steamVoted' | 'steamFavorite' | 'steamFavorites'; itemId: string; on: boolean; ok: boolean; error: string; message: string; vote: 'up' | 'down' | ''; ids: string[] }
  | { type: 'steamAuthor'; owner: string; name: string }
  | { type: 'steamProgress'; id: string; done: number; total: number }
  | { type: 'steamInstalled'; id: string }
  | ({ type: 'steamItems' } & Shelf)
  | { type: 'steamPublishDraft'; kind: Kind; source: string; name: string; description: string; pictures: number; item: string; copied?: boolean }
  | { type: 'steamOwn'; ok: boolean; error: string; message: string; items: OwnItem[]; components: string[] }
  | { type: 'steamDeleted'; itemId: string; ok: boolean; why: string }
  | { type: 'steamPublishCover'; source: string; pictures: boolean; rev: number; error: string }
  | { type: 'steamPublishPicture'; source: string; rev: number }
  | { type: 'steamPublished'; kind: Kind; source: string; name: string; ok: true; itemId: string; updated: boolean; needsLegalAgreement: boolean }
  | { type: 'steamPublished'; kind: Kind; source: string; project: boolean; name: string; ok: false; itemId: string; why: string };

// An item's subscription in what is shown of it.
function marked(id: string, subscribed: boolean): Partial<SteamState> {
  const r = state.results;
  const d = state.details[id];
  return {
    results: { ...r, items: r.items.map(i => (i.id === id ? { ...i, subscribed } : i)) },
    details: d ? { ...state.details, [id]: { ...d, subscribed } } : state.details,
  };
}

function receive(m: SteamMessage) {
  switch (m.type) {
    case 'steamStatus': {
      const { type: _type, ...status } = m;
      const was = steamReady(state.status);
      set({ status });
      // Steam came up: what the page shows is asked for again.
      if (!was && steamReady(status) && state.results.seq) search();
      break;
    }
    case 'steamQuery': {
      const r = state.results;
      if (m.seq !== r.seq) break;
      if (!m.ok) {
        set({ results: { ...r, loading: false, error: { code: m.error, message: m.message } } });
        // Steam may have gone or never been there: the page says which.
        askStatus();
        break;
      }
      const have = new Set(r.items.map(i => i.id));
      const fresh = (m.items ?? []).filter(i => !have.has(i.id));
      const next = typeof m.next === 'number' ? m.next : null;
      set({ results: { ...r, items: [...r.items, ...fresh], total: m.total ?? r.total, hidden: r.hidden + (m.hidden ?? 0), next, loading: false, error: null } });
      // A page whose items were all left out shows nothing: the next one is fetched at once, a few
      // times at most, so that the list does not stop at an empty page.
      if (!fresh.length && next != null && emptyRun < 4) {
        ++emptyRun;
        loadMore();
      } else if (fresh.length) emptyRun = 0;
      break;
    }
    case 'steamDetails':
      if (m.ok && m.item) set({ details: { ...state.details, [m.itemId]: m.item } });
      break;
    case 'steamSubscribe': {
      const subscribing = { ...state.subscribing };
      delete subscribing[m.itemId];
      if (m.ok) set({ subscribing, ...marked(m.itemId, m.on) });
      else {
        set({ subscribing });
        toast(t(m.on ? 'discover.subscribe_failed' : 'discover.unsubscribe_failed', { why: m.message || m.error }));
      }
      break;
    }
    case 'steamVoted':
      if (m.ok) set({ votes: { ...state.votes, [m.itemId]: m.vote } });
      break;
    case 'steamFavorites':
      if (m.ok) set({ favorites: m.ids });
      break;
    case 'steamVote':
    case 'steamFavorite': {
      const asking = { ...state.asking };
      delete asking[m.itemId];
      set({ asking });
      if (!m.ok) {
        toast(t(m.type === 'steamVote' ? 'discover.vote_failed' : 'discover.favorite_failed', { why: m.message || m.error }));
        break;
      }
      if (m.type === 'steamFavorite') {
        const others = (state.favorites ?? []).filter(id => id !== m.itemId);
        set({ favorites: m.on ? [m.itemId, ...others] : others });
        break;
      }
      // Counted here at once: Steam's own count follows in its time.
      const was = state.votes[m.itemId];
      const more = (m.on ? 1 : 0) - (was === 'up' ? 1 : 0);
      const counted = <T extends WorkshopEntry>(i: T): T => (i.id === m.itemId ? { ...i, votesUp: Math.max(0, i.votesUp + more) } : i);
      const d = state.details[m.itemId];
      set({
        votes: { ...state.votes, [m.itemId]: m.on ? 'up' : 'down' },
        results: { ...state.results, items: state.results.items.map(counted) },
        details: d ? { ...state.details, [m.itemId]: counted(d) } : state.details,
      });
      break;
    }
    case 'steamAuthor':
      set({ authors: { ...state.authors, [m.owner]: m.name } });
      break;
    case 'steamProgress':
      set({ progress: { ...state.progress, [m.id]: { done: m.done, total: m.total } } });
      break;
    case 'steamInstalled': {
      const progress = { ...state.progress };
      delete progress[m.id];
      set({ progress });
      break;
    }
    case 'steamItems': {
      const { type: _type, ...shelf } = m;
      // Picked items stay picked while they can still be installed.
      const can = new Set(shelf.items.filter(i => i.state === 'notInstalled' || i.state === 'update').map(i => i.id));
      const progress = { ...state.progress };
      for (const i of shelf.items) if (i.progress) progress[i.id] = i.progress; else if (i.state !== 'downloading') delete progress[i.id];
      const mine = new Set(shelf.items.filter(i => i.subscribed).map(i => i.id));
      set({ shelf, picked: state.picked.filter(id => can.has(id)), leaving: state.leaving && state.leaving.filter(id => mine.has(id)), progress });
      break;
    }
    case 'steamPublishDraft': {
      const { type: _type, ...draft } = m;
      const before = filled.get(m.source);
      // The native side asks Steam for the account's items with it.
      set({ publish: { ...draft, covers: [], picture: 0 }, own: { ...state.own, asking: true, error: null } });
      openDialog({ kind: 'publish', source: m.source, form: before?.form, error: before?.error });
      break;
    }
    case 'steamOwn':
      set({ own: m.ok ? { asking: false, error: null, items: m.items, components: m.components } : { ...state.own, asking: false, error: { code: m.error, message: m.message } } });
      break;
    case 'steamDeleted': {
      const deleting = { ...state.deleting };
      delete deleting[m.itemId];
      const { own } = state;
      const title = own.items?.find(i => i.id === m.itemId)?.title ?? '';
      set({ deleting, own: m.ok && own.items ? { ...own, items: own.items.filter(i => i.id !== m.itemId) } : own });
      if (m.ok) toast(t('published.deleted', { name: title }));
      else if (m.why) toast(t('published.delete_failed', { name: title, why: m.why }));
      break;
    }
    case 'steamPublishCover':
      if (state.publish?.source === m.source) setCover(m.pictures, { rev: m.rev, error: m.error });
      break;
    case 'steamPublishPicture':
      if (state.publish?.source === m.source) set({ publish: { ...state.publish, picture: m.rev } });
      break;
    case 'steamPublished': {
      if (!m.ok) {
        // An item made before the upload failed is the one to go on with.
        const was = filled.get(m.source);
        const item = m.itemId || was?.form.item || '';
        if (was) filled.set(m.source, { form: { ...was.form, item }, error: m.why });
        if (!m.source) openDetails(item);
        else if (!m.project) openPublish(m.kind, m.source);
        else if (getState().project?.id === m.source) publishProject();
        // Closed meanwhile: it starts from what was filled in when it is published next.
        else openDialog({ kind: 'problem', text: t('publish.failed', { why: m.why }) });
        break;
      }
      filled.delete(m.source);
      // The list shows it as it is now.
      if (state.own.items) askOwn();
      if (m.needsLegalAgreement) {
        openDialog({
          kind: 'confirm', title: t('publish.agreement.title'), body: [t('publish.agreement.body', { name: m.name })],
          action: t('publish.agreement.action'), run: () => openInSteam('agreement'),
        });
      } else toast(t(m.updated ? 'publish.done.updated' : 'publish.done.new', { name: m.name }), { label: t('discover.view_in_steam'), op: 'steamShowPublished' });
      break;
    }
  }
}
listen(m => receive(m as unknown as SteamMessage));

/* --- what is shown --- */
// The library's word for an item: what the person subscribes to, as installed or not.
export const shelfItem = (id: string) => state.shelf?.items.find(i => i.id === id);

// Every tag group's names, for the filters and the publish dialog.
export const KIND_TAGS: string[] = TAGS.kind;
// Scene themes only while this build takes scenes (env.scenes): nobody could install one otherwise.
export const typeTags = (scenes: boolean): string[] => TAGS.type.filter(tag => scenes || tag !== 'Scene');
export const GENRE_TAGS: string[] = TAGS.genre;
export const RESOLUTION_TAGS: string[] = TAGS.resolution;
export const RATING_TAGS: string[] = TAGS.rating;
export const CATEGORY_TAGS: string[] = TAGS.category;
