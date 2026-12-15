// 发现: the Steam Workshop inside the app, in the Steam edition (without Steam: DiscoverElsewhere.tsx), with
// Create a wallpaper beside its tools: a wall of previews that loads more
// as it is scrolled, each in its own proportions, in columns of one width, or all of them square. What is
// popular this week comes first until another order or time range is chosen. A search and the filters,
// which open over the page, narrow it. The item
// chosen opens beside the wall, where it is subscribed to, downloaded and installed into the library.
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type ReactNode } from 'react';
import { Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
import { ArrowClockwise16Regular, Checkmark12Filled, Dismiss16Regular, Filter16Regular, Grid16Regular, Heart16Filled, Heart16Regular, Image24Regular, QuestionCircle16Regular, Search16Regular, ThumbDislike16Filled, ThumbDislike16Regular, ThumbLike16Filled, ThumbLike16Regular, Warning16Regular } from '@fluentui/react-icons';
import { WallIcon } from '../icons';
import { t, tn, type Key } from '../i18n';
import { setTab, useStore } from '../store';
import { CreateWallpaper } from './DiscoverElsewhere';
import { Button, cx, IconButton, Progress, Select } from '../ui/controls';
import { BBText } from './bbcode';
import { count, date, percent, size } from './format';
import {
  CATEGORY_TAGS,
  askShelf,
  askStatus,
  authorOf,
  choose,
  clearFilters,
  download,
  favorite,
  filtersOn,
  GENRE_TAGS,
  install,
  KIND_TAGS,
  loadMore,
  openInSteam,
  RATING_TAGS,
  RESOLUTION_TAGS,
  search,
  setFilters,
  setKind,
  setLayout,
  setLibraryTab,
  setRating,
  setScope,
  showComponent,
  steamReady,
  subscribeTo,
  typeTags,
  useSteam,
  vote,
  type Days,
  type Filters,
  type Layout,
  type Scope,
  type Sort,
  type SteamStatus,
  type WorkshopEntry,
} from './state';
import type { Kind } from './publish';
import { descriptorLabel, ratingBadge, tagLabel } from './tags';
import { arrange, CAPTION, type Place } from './wall';

const KINDS: Kind[] = ['theme', 'component'];
const SORTS: Sort[] = ['trend', 'recent', 'subscribed', 'rating'];
const DAYS: Days[] = [1, 7, 30, 90, 365, 0];

export function DiscoverPage() {
  const s = useSteam();
  const ready = steamReady(s.status);

  // The helper starts when the page is first shown; what it last showed stays.
  useEffect(() => {
    askStatus();
    askShelf();
  }, []);
  useEffect(() => {
    if (ready && !s.results.seq) search();
  }, [ready, s.results.seq]);
  // While Steam cannot be used, it is asked again now and then, so the page follows Steam starting.
  useEffect(() => {
    if (!s.status || ready) return;
    const timer = window.setInterval(askStatus, 5000);
    return () => window.clearInterval(timer);
  }, [s.status, ready]);

  const chosen = s.chosen ? s.details[s.chosen] ?? s.results.items.find(i => i.id === s.chosen) ?? null : null;
  return (
    <main className="discover">
      <Toolbar filters={s.filters} layout={s.layout} disabled={!ready} />
      <div className={cx('disc-body', chosen && 'with-detail')}>
        <div className="disc-results scroll" aria-busy={s.results.loading || undefined}>
          {ready && s.filters.scope && <ScopeLine scope={s.filters.scope} />}
          {!s.status ? <Placeholders /> : !ready ? <SteamProblem status={s.status} /> : <Results />}
        </div>
        {chosen && <Detail key={chosen.id} item={chosen} />}
      </div>
    </main>
  );
}

function Toolbar({ filters: f, layout, disabled }: { filters: Filters; layout: Layout; disabled: boolean }) {
  const [text, setText] = useState(f.text);
  useEffect(() => setText(f.text), [f.text]);
  const on = filtersOn(f);
  const other: Layout = layout === 'wall' ? 'squares' : 'wall';
  return (
    <div className="disc-head">
      <label className="field sm disc-search">
        <Search16Regular />
        <input type="search" aria-label={t('discover.search')} placeholder={t('discover.search')} value={text} spellCheck={false} disabled={disabled}
          onChange={e => { setText(e.currentTarget.value); setFilters(f.scope ? { text: e.currentTarget.value, scope: null } : { text: e.currentTarget.value }); }} />
      </label>
      <Select size="sm" label={t('discover.kind')} className="disc-order" disabled={disabled} value={f.kind}
        options={KINDS.map(v => ({ value: v, label: t(`discover.kind.${v}`) }))} onChange={v => setKind(v as Kind)} />
      {!f.scope && (
        <Select size="sm" label={t('discover.sort')} className="disc-order" disabled={disabled} value={f.sort}
          options={SORTS.map(v => ({ value: v, label: t(`discover.sort.${v}`) }))} onChange={v => setFilters({ sort: v as Sort })} />
      )}
      {!f.scope && f.sort === 'trend' && (
        <Select size="sm" label={t('discover.days')} className="disc-order" disabled={disabled} value={String(f.days)}
          options={DAYS.map(v => ({ value: String(v), label: t(`discover.days.${v}`) }))} onChange={v => setFilters({ days: +v as Days })} />
      )}
      <Popover trapFocus positioning={{ position: 'below', align: 'start', offset: 6 }}>
        <PopoverTrigger disableButtonEnhancement>
          <Button size="sm" variant="ghost" disabled={disabled} icon={<Filter16Regular />} aria-label={on ? t('discover.filters_n', { n: on }) : undefined}>
            {t('discover.filters')}
            {on > 0 && <span className="disc-on num" aria-hidden="true">{on}</span>}
          </Button>
        </PopoverTrigger>
        <PopoverSurface className="popover disc-filters" aria-label={t('discover.filters')}>
          <FilterFields filters={f} />
        </PopoverSurface>
      </Popover>
      {/* Shows the layout it changes to. */}
      <IconButton size="sm" disabled={disabled} label={t(`discover.layout.${other}`)} icon={other === 'wall' ? <WallIcon /> : <Grid16Regular />} onClick={() => setLayout(other)} />
      <CreateWallpaper />
    </div>
  );
}

// Whose items these are, when they are one account's, and the way back to everyone's.
function ScopeLine({ scope }: { scope: Scope }) {
  return (
    <div className="disc-scope">
      <h2 className="t-h ellipsis">{scope.list === 'favorites' ? t('discover.favorites') : t('discover.by_author', { name: scope.name || t('discover.author') })}</h2>
      <Button size="sm" onClick={() => setScope(null)}>{t('discover.everyone')}</Button>
    </div>
  );
}

function FilterFields({ filters: f }: { filters: Filters }) {
  const favorites = f.scope?.list === 'favorites';
  return (
    <>
      <div className="disc-chips">
        <Chip on={favorites} onChange={on => setScope(on ? { list: 'favorites' } : null)}>{t('discover.favorites')}</Chip>
      </div>
      {f.kind === 'component' ? <Choices label={t('discover.category')} values={CATEGORY_TAGS} value={f.category} onChange={category => setFilters({ category })} /> : <ThemeFields filters={f} />}
      <div className="disc-group" role="group" aria-label={t('discover.age')}>
        <span className="t-cap">{t('discover.age')}</span>
        <div className="disc-chips">
          {RATING_TAGS.map(v => <Chip key={v} on={f.ratings.includes(v)} onChange={on => setRating(v, on)}>{tagLabel(v)}</Chip>)}
          {/* Beside the last, R-18: what Steam lets be published at all. */}
          <IconButton size="xs" quiet className="disc-rules" label={t('discover.age.rules')} icon={<QuestionCircle16Regular />} onClick={() => openInSteam('rules')} />
        </div>
      </div>
      <div className="disc-clear">
        <Button size="sm" disabled={!filtersOn(f)} onClick={() => clearFilters()}>{t('discover.clear')}</Button>
      </div>
    </>
  );
}

function ThemeFields({ filters: f }: { filters: Filters }) {
  const { scenes } = useStore().env;
  return (
    <>
      <Choices label={t('discover.type')} values={typeTags(scenes)} value={f.type} onChange={type => setFilters({ type })} />
      <div className="disc-group">
        <span className="t-cap">{t('discover.genre')}</span>
        <Select size="sm" label={t('discover.genre')} value={f.genre}
          options={[{ value: '', label: t('discover.genre.any') }, ...GENRE_TAGS.map(v => ({ value: v, label: tagLabel(v) }))]}
          onChange={genre => setFilters({ genre })} />
      </div>
      <Choices label={t('discover.resolution')} values={RESOLUTION_TAGS} value={f.resolution} onChange={resolution => setFilters({ resolution })} />
      <div className="disc-group" role="group" aria-label={t('discover.content')}>
        <span className="t-cap">{t('discover.content')}</span>
        <div className="disc-chips">
          <Chip on={f.sound} onChange={sound => setFilters({ sound })}>{tagLabel('Sound')}</Chip>
          <Chip on={f.components} onChange={components => setFilters({ components })}>{tagLabel('Components')}</Chip>
          <Chip on={f.custom} onChange={custom => setFilters({ custom })}>{tagLabel('Custom components')}</Chip>
        </div>
      </div>
    </>
  );
}

// One tag of a group, or none: the one chosen, chosen again, is let go.
function Choices({ label, values, value, onChange }: { label: string; values: string[]; value: string; onChange: (v: string) => void }) {
  return (
    <div className="disc-group" role="group" aria-label={label}>
      <span className="t-cap">{label}</span>
      <div className="disc-chips">
        {values.map(v => <Chip key={v} on={v === value} onChange={on => onChange(on ? v : '')}>{tagLabel(v)}</Chip>)}
      </div>
    </div>
  );
}

// A filter that is on or off, as a button that stays pressed.
function Chip({ on, onChange, children }: { on: boolean; onChange: (on: boolean) => void; children: string }) {
  return <button type="button" className="fchip" aria-pressed={on} onClick={() => onChange(!on)}>{children}</button>;
}

// Why Steam cannot be used, and what to do.
export function SteamProblem({ status }: { status: SteamStatus }) {
  const which = status.steam !== 'ok' ? status.steam : !status.loggedOn ? 'not_logged_on' : 'not_owned';
  const known = ['not_running', 'missing_dll', 'no_appid', 'init_failed', 'helper_failed', 'helper_exited', 'not_logged_on', 'not_owned'];
  const key = known.includes(which) ? which : 'init_failed';
  return (
    <State title={t(`steam.state.${key}` as Key)} detail={key === 'init_failed' || key === 'missing_dll' ? t(`steam.state.${key}.detail`) : undefined}>
      {key === 'not_running' && <Button onClick={() => openInSteam('steam')}>{t('discover.start_steam')}</Button>}
      <Button icon={<ArrowClockwise16Regular />} onClick={askStatus}>{t('discover.retry')}</Button>
    </State>
  );
}

function State({ title, detail, children }: { title: string; detail?: string; children?: ReactNode }) {
  return (
    <div className="disc-state" role="status">
      <h2 className="t-h">{title}</h2>
      {detail && <p className="t-cap selectable">{detail}</p>}
      {children && <div className="disc-state-acts">{children}</div>}
    </div>
  );
}

// How wide the element given to the returned ref is, as the window and the item beside the wall leave room.
function useWidth() {
  const [el, ref] = useState<HTMLDivElement | null>(null);
  const [width, setWidth] = useState(0);
  useLayoutEffect(() => {
    if (!el) return;
    const read = () => setWidth(el.clientWidth);
    const seen = new ResizeObserver(read);
    seen.observe(el);
    read();
    return () => seen.disconnect();
  }, [el]);
  return { el, ref, width };
}

const at = (p: Place, caption = CAPTION) => ({ left: p.x, top: p.y, width: p.width, height: p.picture + caption });

function Placeholders() {
  const { ref, width } = useWidth();
  const wall = useMemo(() => arrange(new Array(18).fill(1), width), [width]);
  return (
    <div ref={ref} className="disc-wall" style={{ height: wall.height }} aria-hidden="true">
      {width > 0 && wall.places.map((p, i) => (
        <div key={i} className="dcard ghost" style={at(p)}>
          <span className="dpic" style={{ height: p.picture }} />
          <span className="dline" />
        </div>
      ))}
    </div>
  );
}

// The proportions of the previews, read from the pictures themselves: Steam does not say them. A card
// has its place once those before it have theirs, so it is shown only then and never moves after; a
// picture that takes longer than this, or cannot be fetched, gets a square. The answer is for the first
// items, as many as are known in a row.
const WAIT_MS = 2500;
const measured = new Map<string, number>();  // by address
function useRatios(items: WorkshopEntry[], seq: number, wanted: boolean): number[] {
  const of = useRef({ seq, given: new Map<string, number>(), late: new Set<string>(), pending: new Map<string, { image: HTMLImageElement; until: number }>() });
  if (of.current.seq !== seq) of.current = { seq, given: new Map(), late: new Set(), pending: new Map() };
  const [, again] = useState(0);
  useEffect(() => {
    const { late, pending } = of.current;
    if (!wanted) return;
    for (const { preview } of items) {
      if (!preview || measured.has(preview) || late.has(preview) || pending.has(preview)) continue;
      const image = new Image();
      image.referrerPolicy = 'no-referrer';
      image.onerror = () => late.add(preview);
      image.src = preview;
      pending.set(preview, { image, until: performance.now() + WAIT_MS });
    }
    if (!pending.size) return;
    // A picture's size is known from its first bytes, before all of it is there.
    const timer = window.setInterval(() => {
      let changed = false;
      for (const [url, { image, until }] of pending) {
        if (image.naturalWidth) measured.set(url, image.naturalWidth / image.naturalHeight);
        else if (performance.now() > until) late.add(url);
        else if (!late.has(url)) continue;
        pending.delete(url);
        changed = true;
      }
      if (changed) again(n => n + 1);
      if (!pending.size) window.clearInterval(timer);
    }, 60);
    return () => window.clearInterval(timer);
  }, [items, wanted]);
  if (!wanted) return items.map(() => 1);
  const out: number[] = [];
  const { given, late } = of.current;
  for (const { id, preview } of items) {
    const ratio = given.get(id) ?? (!preview || late.has(preview) ? 1 : measured.get(preview));
    if (ratio === undefined) break;
    given.set(id, ratio);
    out.push(ratio);
  }
  return out;
}

function Results() {
  const s = useSteam();
  const r = s.results;
  const end = useRef<HTMLDivElement>(null);
  const { el, ref, width } = useWidth();
  const ratios = useRatios(r.items, r.seq, s.layout === 'wall');
  const wall = useMemo(() => arrange(ratios, width), [ratios.join(), width]);
  // Scrolled to the end, the next page comes, once what there is is shown.
  const whole = ratios.length === r.items.length;
  useEffect(() => {
    const el = end.current;
    if (!el || !whole) return;
    const seen = new IntersectionObserver(entries => entries.some(e => e.isIntersecting) && loadMore(), { rootMargin: '600px' });
    seen.observe(el);
    return () => seen.disconnect();
  }, [r.seq, r.items.length, r.next, whole]);

  // Laid out for another width, or the other way, the card one was at stays where it was on screen:
  // the one chosen, or just let go of, if it is in view, else the first in view.
  const before = useRef<{ places: Place[]; seq: number } | null>(null);
  const held = useRef(s.chosen);
  // How far the wall was scrolled while it was laid out as before: laid out shorter, the browser has cut it
  // down to what is left by the time the new layout can be looked at, and says so only later.
  const scrolled = useRef(0);
  useEffect(() => {
    const scroller = el?.closest<HTMLElement>('.scroll');
    if (!scroller) return;
    const read = () => { scrolled.current = scroller.scrollTop; };
    read();
    scroller.addEventListener('scroll', read, { passive: true });
    return () => scroller.removeEventListener('scroll', read);
  }, [el]);
  if (s.chosen) held.current = s.chosen;
  useLayoutEffect(() => {
    const scroller = el?.closest<HTMLElement>('.scroll');
    const was = before.current;
    before.current = { places: wall.places, seq: r.seq };
    if (!scroller || !was || was.seq !== r.seq || !was.places.length || !wall.places.length || scrolled.current < 1) return;
    if (was.places[0].width === wall.places[0].width && was.places[0].picture === wall.places[0].picture) return;
    const top = scrolled.current, foot = top + scroller.clientHeight;
    const inView = (p?: Place) => !!p && p.y + p.picture > top && p.y < foot;
    const chosen = r.items.findIndex(i => i.id === held.current);
    const i = inView(was.places[chosen]) ? chosen : was.places.findIndex(inView);
    if (i >= 0 && wall.places[i]) scroller.scrollTop = top + wall.places[i].y - was.places[i].y;
    scrolled.current = scroller.scrollTop;
  }, [wall]);

  if (r.error && !r.items.length) {
    return (
      <State title={t('discover.error')} detail={r.error.message || r.error.code}>
        <Button icon={<ArrowClockwise16Regular />} onClick={search}>{t('discover.retry')}</Button>
      </State>
    );
  }
  if (!r.items.length && !r.loading) {
    const narrowed = !!s.filters.text.trim() || filtersOn(s.filters) > 0;
    return (
      <State title={t('discover.empty')} detail={r.hidden ? tn('discover.hidden', r.hidden) : undefined}>
        {narrowed && <Button onClick={() => clearFilters(true)}>{t('discover.clear')}</Button>}
      </State>
    );
  }
  if (!ratios.length) return <Placeholders />;
  return (
    <>
      <div ref={ref} className="disc-wall" style={{ height: wall.height }} role="list" aria-label={t('discover.results')}>
        {width > 0 && wall.places.map((p, i) => <Card key={r.items[i].id} item={r.items[i]} place={p} chosen={s.chosen === r.items[i].id} />)}
      </div>
      <div ref={end} className="disc-end t-cap">
        {r.loading || !whole ? t('discover.loading') : r.error ? (
          <>
            <span>{r.error.message || t('discover.error')}</span>
            <Button size="sm" onClick={search}>{t('discover.retry')}</Button>
          </>
        ) : r.next != null ? <Button size="sm" onClick={loadMore}>{t('discover.more')}</Button> : (
          <>
            <span className="num">{[tn('discover.count', r.total), r.hidden ? tn('discover.hidden', r.hidden) : ''].filter(Boolean).join(' · ')}</span>
            <button type="button" className="link" onClick={() => openInSteam('workshop')}>{t('discover.open_workshop')}</button>
          </>
        )}
      </div>
    </>
  );
}

// A preview from Steam's servers; without one, or when it cannot be fetched, a plain frame.
export function Preview({ url, alt = '' }: { url: string; alt?: string }) {
  const [failed, setFailed] = useState(false);
  if (!url || failed) return <span className="dpic-none" aria-hidden="true"><Image24Regular /></span>;
  return <img src={url} alt={alt} loading="lazy" decoding="async" draggable={false} referrerPolicy="no-referrer" onError={() => setFailed(true)} />;
}

function Card({ item, place, chosen }: { item: WorkshopEntry; place: Place; chosen: boolean }) {
  const s = useSteam();
  const shelf = s.shelf?.items.find(i => i.id === item.id);
  const subscribed = shelf ? shelf.subscribed : item.subscribed;
  const badge = ratingBadge(item.rating);
  return (
    <div role="listitem" className="dcard-cell" style={at(place)}>
      <button type="button" className={cx('dcard', chosen && 'on', subscribed && 'have')} data-item={item.id} aria-pressed={chosen} title={item.title}
        onClick={() => choose(chosen ? null : item.id)}>
        <span className="dpic" style={{ height: place.picture }}>
          <Preview url={item.preview} />
          {badge && <span className="dbadge">{badge}</span>}
          {subscribed && <span className="dhave" role="img" aria-label={t('discover.subscribed')}><Checkmark12Filled /></span>}
        </span>
        <span className="dname ellipsis">{item.title}</span>
        <span className="dby ellipsis">{authorOf(item)}</span>
      </button>
    </div>
  );
}

// The item chosen, beside the results: large, what it is, and what can be done with it here.
function Detail({ item }: { item: WorkshopEntry }) {
  const s = useSteam();
  const shelf = s.shelf?.items.find(i => i.id === item.id);
  const subscribed = shelf ? shelf.subscribed : item.subscribed;
  const busy = !!s.subscribing[item.id];
  const progress = s.progress[item.id] ?? shelf?.progress;
  const author = authorOf(item);
  // Its rating has a line of its own, and everything here is of the kind chosen.
  const shownTags = item.tags.filter(tag => !RATING_TAGS.includes(tag) && !KIND_TAGS.includes(tag));
  const pane = useRef<HTMLElement>(null);
  // Opened, the keyboard is in it; closed, it goes back to the item's card.
  useEffect(() => pane.current?.querySelector<HTMLButtonElement>('.dd-top button')?.focus({ preventScroll: true }), []);
  const shut = () => {
    choose(null);
    document.querySelector<HTMLButtonElement>(`.dcard[data-item="${item.id}"]`)?.focus({ preventScroll: true });
  };
  return (
    <aside ref={pane} className="disc-detail" aria-label={t('discover.detail')}
      onKeyDown={e => { if (e.key === 'Escape') { e.stopPropagation(); shut(); } }}>
      <div className="dd-scroll">
        <div className="dd-top">
          <IconButton size="sm" label={t('discover.close')} icon={<Dismiss16Regular />} onClick={shut} />
        </div>
        <div className="dd-pic"><Preview url={item.preview} /></div>
        <h2 className="dd-title selectable">{item.title}</h2>
        {/* Opens the author's other items. */}
        {author && (
          <button type="button" className="link dd-author ellipsis" title={t('discover.by_author', { name: author })}
            onClick={() => setScope({ list: 'author', owner: item.owner, name: author })}>{author}</button>
        )}
        <Actions item={item} subscribed={subscribed} busy={busy} progress={progress} />
        <Opinion item={item} />
        <button type="button" className="link dd-steam" onClick={() => openInSteam('item', item.id)}>{t('discover.view_in_steam')}</button>
        <dl className="facts dd-facts">
          <dt>{t('discover.subscribers')}</dt>
          <dd className="num">{count(item.subscriptions)}</dd>
          {item.fileSize > 0 && (
            <>
              <dt>{t('discover.size')}</dt>
              <dd className="num">{size(item.fileSize)}</dd>
            </>
          )}
          {item.timeUpdated > 0 && (
            <>
              <dt>{t('discover.updated')}</dt>
              <dd className="num">{date(item.timeUpdated)}</dd>
            </>
          )}
          {item.rating && (
            <>
              <dt>{t('discover.age')}</dt>
              <dd>{tagLabel(item.rating)}</dd>
            </>
          )}
          {shownTags.length > 0 && (
            <>
              <dt>{t('discover.tags')}</dt>
              <dd>{shownTags.map(tagLabel).join(t('list.join'))}</dd>
            </>
          )}
          {item.descriptors.length > 0 && (
            <>
              <dt>{t('discover.descriptors')}</dt>
              <dd>{item.descriptors.map(descriptorLabel).join(t('list.join'))}</dd>
            </>
          )}
        </dl>
        {item.description.trim() ? <BBText className="dd-text selectable" text={item.description} /> : <p className="t-cap3">{t('discover.no_description')}</p>}
      </div>
    </aside>
  );
}

// The person's vote, with how many like it, and whether it is among their favourites.
function Opinion({ item }: { item: WorkshopEntry }) {
  const s = useSteam();
  const mine = s.votes[item.id] ?? '';
  const liked = !!s.favorites?.includes(item.id);
  const busy = !!s.asking[item.id];
  return (
    <div className="dd-opinion">
      <Button size="sm" variant="ghost" disabled={busy} aria-pressed={mine === 'up'} className={cx(mine === 'up' && 'on')} icon={mine === 'up' ? <ThumbLike16Filled /> : <ThumbLike16Regular />}
        aria-label={t('discover.vote_up') + ' · ' + tn('discover.liked.value', item.votesUp, { votes: count(item.votesUp) })} title={t('discover.vote_up')} onClick={() => vote(item.id, true)}>
        <span className="num">{count(item.votesUp)}</span>
      </Button>
      <IconButton size="sm" disabled={busy} aria-pressed={mine === 'down'} className={cx(mine === 'down' && 'on')} label={t('discover.vote_down')}
        icon={mine === 'down' ? <ThumbDislike16Filled /> : <ThumbDislike16Regular />} onClick={() => vote(item.id, false)} />
      <IconButton size="sm" disabled={busy || !s.favorites} aria-pressed={liked} className={cx(liked && 'on')} label={t(liked ? 'theme.unfavorite' : 'theme.favorite')}
        icon={liked ? <Heart16Filled /> : <Heart16Regular />} onClick={() => favorite(item.id, !liked)} />
    </div>
  );
}

// Subscribe first; once subscribed, its files come down by themselves, then it goes into the
// library with an administrator's approval.
function Actions({ item, subscribed, busy, progress }: { item: WorkshopEntry; subscribed: boolean; busy: boolean; progress?: { done: number; total: number } }) {
  const s = useSteam();
  const shelf = s.shelf?.items.find(i => i.id === item.id);
  if (!subscribed) {
    return (
      <div className="dd-acts">
        <Button variant="primary" disabled={busy} onClick={() => subscribeTo(item.id, true)}>{t('discover.subscribe')}</Button>
      </div>
    );
  }
  const state = shelf?.state;
  const component = shelf?.kind === 'component';
  let main: ReactNode = null;
  if (progress || state === 'downloading') {
    const p = progress ? percent(progress.done, progress.total) : 0;
    main = (
      <div className="dd-progress">
        <Progress value={p} label={t('discover.downloading', { percent: p })} />
        <span className="t-cap num">{t('discover.downloading', { percent: p })}</span>
      </div>
    );
  } else if (state === 'notInstalled' || state === 'update') {
    main = (
      <Button variant="primary" shield onClick={() => install([item.id])}>
        {t(state === 'update' ? 'discover.install_update' : component ? 'discover.install_component' : 'discover.install')}
      </Button>
    );
  } else if (state === 'installed') {
    main = (
      <>
        <span className="t-cap">{t(component ? 'discover.installed_component' : 'discover.installed')}</span>
        {component ? <Button size="sm" onClick={() => showComponent(shelf!.component)}>{t('discover.show_in_components')}</Button>
          : <Button size="sm" onClick={() => { setLibraryTab('workshop'); setTab('mine'); }}>{t('discover.show_in_library')}</Button>}
      </>
    );
  } else if (state === 'notDownloaded') {
    main = <Button onClick={() => download(item.id)}>{t('discover.download')}</Button>;
  }
  return (
    <>
      <div className="dd-acts">
        {main}
        <Button disabled={busy} onClick={() => subscribeTo(item.id, false)}>{t('discover.unsubscribe')}</Button>
      </div>
      {shelf?.problem && (
        <p className="dd-problem t-cap selectable"><Warning16Regular />{shelf.problem}</p>
      )}
    </>
  );
}
