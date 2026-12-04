// What the component library page and the theme page's list of components to add share: a
// component's picture, the words under its name, its kind, and finding and sorting components.
import { t as tr, tn, type Key } from '../i18n';
import { componentPreviewUrl, componentUrl, wallpaperUrl } from '../native';
import { getState, themeOf } from '../store';
import type { ComponentEntry } from '../types';
import { cx } from '../ui/controls';

// The component library's kinds, in the order the page lists them (components.h kComponentCategories),
// then the kind of a component that names none of them.
export const KINDS = ['time', 'weather', 'media', 'tasks', 'system', 'text', 'picture', 'control'] as const;
export const kindOf = (c: ComponentEntry) => ((KINDS as readonly string[]).includes(c.category) ? c.category : 'other');
export const kindName = (kind: string) => tr(`complib.cat.${kind}` as Key);
export const SOURCES = ['builtin', 'standalone', 'theme', 'plugin'] as const;
export const sourceName = (source: string) => tr(`complib.src.${source}` as Key);

// The words under its name: built in, which theme or plugin it came with, or who made it.
export function byline(c: ComponentEntry) {
  if (c.source === 'builtin') return tr('complib.by.builtin');
  if (c.source === 'theme') return tr('complib.by.theme', { name: c.origin });
  if (c.source === 'plugin') return tr('complib.by.plugin', { name: c.origin });
  return c.author || tr('complib.by.imported');
}

// Installed within the last two weeks.
const RECENT_MS = 14 * 24 * 60 * 60 * 1000;
export const isRecent = (c: ComponentEntry) => c.installed > 0 && Date.now() - c.installed <= RECENT_MS;

// What a list shows: everything, the components some theme shows, those installed lately, one kind
// ('kind:time') or one source ('source:theme').
export type Filter = string;
export function passes(c: ComponentEntry, filter: Filter) {
  if (filter === 'all') return true;
  if (filter === 'used') return c.users.length > 0;
  if (filter === 'recent') return isRecent(c);
  const [what, value] = filter.split(':');
  return what === 'kind' ? kindOf(c) === value : what === 'source' ? c.source === value : true;
}

// Each word typed is in the name, the author, the kind or where it came from.
export function matches(c: ComponentEntry, query: string) {
  const words = query.trim().toLocaleLowerCase().split(/\s+/).filter(Boolean);
  if (!words.length) return true;
  const hay = [c.name, c.description, c.author, kindName(kindOf(c)), c.origin, byline(c)].join(' ').toLocaleLowerCase();
  return words.every(w => hay.includes(w));
}

// 'default' lists the built-in components in the host's order (their rank), then the others by name.
export type Sort = 'default' | 'name' | 'recent' | 'used';
export function sorted(list: ComponentEntry[], sort: Sort) {
  const byName = (a: ComponentEntry, b: ComponentEntry) => a.name.localeCompare(b.name, getState().env.lang || undefined);
  const out = [...list];
  if (sort === 'default') out.sort((a, b) => (a.rank < 0 ? 1 : 0) - (b.rank < 0 ? 1 : 0) || a.rank - b.rank || byName(a, b));
  else if (sort === 'recent') out.sort((a, b) => b.installed - a.installed || byName(a, b));
  else if (sort === 'used') out.sort((a, b) => b.users.length - a.users.length || byName(a, b));
  else out.sort(byName);
  return out;
}

// Components by kind, in the kinds' order, leaving out kinds with none.
export function byKind(list: ComponentEntry[]) {
  return [...KINDS, 'other'].map(k => [k, list.filter(c => kindOf(c) === k)] as const).filter(([, l]) => l.length > 0);
}

export const countLabel = (n: number) => tn('complib.count', n);

// The picture behind components drawn on their own: the wallpaper of the theme in use, darkened and
// blurred by the page, so that a component shows as it would on a lock screen.
export function backdropUrl() {
  const s = getState();
  const theme = themeOf(s.lib?.current ?? '');
  return theme && theme.wallpaperRef ? wallpaperUrl(theme.wallpaperRef) : '';
}

// A component's picture: its author's, filling the frame, or the component drawn with its samples
// over the backdrop. `caption` says which it is, at the frame's foot.
export function ComponentPicture({ c, caption, className }: { c: ComponentEntry; caption?: boolean; className?: string }) {
  const back = backdropUrl();
  return (
    <span className={cx('cpic', className)}>
      {c.preview ? (
        <img className="cover" src={componentPreviewUrl(c.id, c.installed)} alt="" draggable={false} />
      ) : (
        <>
          {back && <img className="back" src={back} alt="" draggable={false} />}
          <img className="drawn" src={componentUrl(c.id, c.installed)} alt="" draggable={false} loading="lazy" />
        </>
      )}
      {caption && <span className="cap">{tr(c.preview ? 'complib.author_picture' : 'complib.sample')}</span>}
    </span>
  );
}
