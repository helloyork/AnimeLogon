// The component library: every installed component, by kind and by where it came from down the
// left, as pictures in a grid. A click opens its details in a panel laid over the right of the page,
// so the grid under it never moves; another click shows another component there, and Esc or the
// close button puts it away. From the details a component is added to any theme, or deleted.
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, Copy16Regular, Delete16Regular, Dismiss16Regular, Search16Regular } from '@fluentui/react-icons';
import { t as tr, tn, list as joined, type Key } from '../i18n';
import { send, thumbUrl } from '../native';
import { copyText, favoritesFirst, getState, openDialog, openFeed, openTheme, setState, themeOf, useStore } from '../store';
import type { ComponentEntry, ComponentLog } from '../types';
import { Button, cx, IconButton, Select } from '../ui/controls';
import { AuthorWords, byAuthor, capabilityDetail } from '../dialogs/Capabilities';
import { askShelf, getSteam, installFlow, openInSteam, shownComponent, useSteam } from '../steam/state';
import { WorkshopShelf } from '../steam/WorkshopShelf';
import { byline, ComponentPicture, countLabel, type Filter, isRecent, KINDS, kindName, kindOf, matches, passes, type Sort, sorted, SOURCES, sourceName } from './shared';

export function ComponentsPage() {
  const s = useStore();
  const steam = useSteam();
  // Opened at a component of the Workshop's, from the discover page.
  const [filter, setFilter] = useState<Filter>(() => (s.env.steam && getSteam().component ? 'workshop' : 'all'));
  const [query, setQuery] = useState('');
  const [sort, setSort] = useState<Sort>('default');
  const [open, setOpen] = useState<string | null>(() => getSteam().component || null);
  useEffect(() => {
    if (!s.env.steam) return;
    shownComponent();
    askShelf();
  }, []);
  const items = steam.shelf?.items.filter(i => i.kind === 'component') ?? [];
  const workshop = filter === 'workshop';
  // Installed on its own, but from the Workshop: that is where it came from.
  const from = items.map(i => i.component).filter(Boolean).join();
  const all = useMemo(() => s.lib!.components.map(c => (from.includes(c.id) ? { ...c, source: 'workshop' as const } : c)), [s.lib, from]);
  const shown = useMemo(() => sorted(all.filter(c => passes(c, filter) && matches(c, query)), sort), [all, filter, query, sort]);
  const chosen = open ? all.find(c => c.id === open) ?? null : null;

  // Esc puts the details away, unless a menu or a dialog is open over them.
  useEffect(() => {
    if (!chosen) return;
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Escape' || getState().dialogs.length || document.querySelector('[role="menu"], [role="listbox"]')) return;
      setOpen(null);
    };
    document.addEventListener('keydown', key);
    return () => document.removeEventListener('keydown', key);
  }, [chosen]);

  return (
    <main className="complib">
      <Rail all={all} workshop={s.env.steam ? items.length : null} filter={filter} pick={setFilter} />
      <div className="scroll">
        <div className="page complib-page">
          <div className="pagehead">
            <h1 className="t-title">{tr('complib.title')}</h1>
            <span className="t-cap">{countLabel(all.length)}</span>
            <div className="actions">
              <label className="field sm complib-search">
                <Search16Regular />
                <input type="search" aria-label={tr('complib.search')} placeholder={tr('complib.search')} value={query} spellCheck={false}
                  onChange={e => setQuery(e.currentTarget.value)} />
              </label>
              <Select size="sm" label={tr('complib.sort')} className="complib-sort" disabled={workshop} value={sort} onChange={v => setSort(v as Sort)}
                options={(['default', 'name', 'recent', 'used'] as Sort[]).map(v => ({ value: v, label: tr(`complib.sort.${v}` as Key) }))} />
              {/* A file dialog, then the administrator's approval to install the component. */}
              <Button size="sm" shield disabled={!!s.busy} onClick={() => send('importComponent', { add: false })}>{tr('complib.import')}</Button>
            </div>
          </div>
          {workshop ? <WorkshopShelf kind="component" query={query} open={open} onOpen={setOpen} /> : shown.length ? (
            <div className="cgrid">
              {shown.map(c => (
                <button key={c.id} type="button" className={cx('ctile', open === c.id && 'on')} aria-pressed={open === c.id}
                  onClick={() => setOpen(open === c.id ? null : c.id)}>
                  <ComponentPicture c={c} />
                  <span className="nm ellipsis">{c.name}</span>
                  <span className="by ellipsis">{byline(c)}</span>
                  {c.description && <Description text={c.description} />}
                </button>
              ))}
            </div>
          ) : (
            <p className="complib-empty">{query.trim() ? tr('complib.none_found', { q: query.trim() }) : tr('complib.none_here')}</p>
          )}
        </div>
      </div>
      {chosen && <Details key={chosen.id} c={chosen} close={() => setOpen(null)} />}
    </main>
  );
}

// What a component is, under its name: whole in up to four lines (components.css), which every
// built-in component's description takes in each language at the narrowest a card gets. A longer one
// is cut there and says the whole of it when pointed at, as the details do.
function Description({ text }: { text: string }) {
  const ref = useRef<HTMLSpanElement>(null);
  const [cut, setCut] = useState(false);
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const measure = () => setCut(el.scrollHeight > el.clientHeight + 1);
    measure();
    const watch = new ResizeObserver(measure);
    watch.observe(el);
    return () => watch.disconnect();
  }, [text]);
  return <span ref={ref} className="ds" title={cut ? text : undefined}>{text}</span>;
}

// Down the left: everything, what is in use, what came lately, then each kind and each source that
// has components, with how many. In the Steam edition the Workshop is a source whatever came from it:
// its items subscribed to, those not installed yet among them.
function Rail({ all, workshop, filter, pick }: { all: ComponentEntry[]; workshop: number | null; filter: Filter; pick: (f: Filter) => void }) {
  const item = (f: Filter, label: string, n = all.filter(c => passes(c, f)).length) => {
    return (
      <button key={f} type="button" role="tab" aria-selected={filter === f} className="crail-item" onClick={() => pick(f)}>
        <span className="ellipsis">{label}</span>
        <span className="n num">{n}</span>
      </button>
    );
  };
  const kinds = [...KINDS, 'other'].filter(k => all.some(c => kindOf(c) === k));
  const sources = SOURCES.filter(src => all.some(c => c.source === src));
  return (
    <nav className="crail" aria-label={tr('complib.nav')}>
      <div role="tablist" aria-orientation="vertical">
        {item('all', tr('complib.all'))}
        {all.some(c => c.users.length) && item('used', tr('complib.used'))}
        {all.some(isRecent) && item('recent', tr('complib.recent'))}
        <div className="crail-head">{tr('complib.kinds')}</div>
        {kinds.map(k => item('kind:' + k, kindName(k)))}
        <div className="crail-head">{tr('complib.sources')}</div>
        {sources.map(src => item('source:' + src, sourceName(src)))}
        {workshop !== null && item('workshop', tr('library.tab.workshop'), workshop)}
      </div>
    </nav>
  );
}

// One component's details, over the right of the page.
function Details({ c, close }: { c: ComponentEntry; close: () => void }) {
  const s = useStore();
  const users = c.users.map(themeOf).filter((x): x is NonNullable<typeof x> => !!x);
  const feed = c.capabilities.some(x => x.id === 'feed');
  const lines = c.capabilities.filter(x => x.id !== 'feed');
  // A component with a script of its own: its logs and last crash, read again each time it opens.
  const scripted = c.capabilities.some(x => x.id === 'backend' || x.id === 'frontend');
  useEffect(() => {
    if (!scripted) return;
    setState({ componentLog: null });
    send('componentLog', { component: c.id });
  }, [c.id, scripted]);
  const log = s.componentLog && s.componentLog.component === c.id ? s.componentLog : null;
  const date = c.installed ? new Date(c.installed).toLocaleDateString(s.env.lang || undefined, { year: 'numeric', month: 'long', day: 'numeric' }) : '';
  // The theme in use first, then the favourites, then the rest.
  const current = s.lib!.current;
  const themes = favoritesFirst(s.lib!.themes);
  const targets = [...themes.filter(x => x.id === current), ...themes.filter(x => x.id !== current)];
  // The Workshop item it was installed from.
  const item = useSteam().shelf?.items.find(i => i.component === c.id);
  const remove = () => {
    const names = users.map(x => x.name);
    openDialog({
      kind: 'confirm', title: tr('complib.delete.title', { name: c.name }), action: tr('complib.delete'), elevated: true,
      body: [names.length ? tn('complib.delete.used', names.length, { names: joined(names) }) : tr('complib.delete.body')],
      run: () => { close(); send('removeComponent', { component: c.id }); },
    });
  };
  return (
    <aside className="cdetails" aria-label={c.name}>
      <IconButton size="sm" className="cdetails-close" label={tr('complib.close')} icon={<Dismiss16Regular />} onClick={close} />
      <ComponentPicture c={c} caption className="big" />
      <h2 className="t-h">{c.name}</h2>
      <p className="t-cap by">{byline(c)}</p>
      {c.description && <p className="cdetails-desc selectable">{c.description}</p>}
      <div className="cdetails-acts">
        <Menu positioning={{ position: 'below', align: 'start', offset: 4 }}>
          <MenuTrigger disableButtonEnhancement>
            <Button size="sm" variant="primary" icon={<Add16Regular />}>{tr('complib.add_to')}</Button>
          </MenuTrigger>
          <MenuPopover className="menu">
            <MenuList className="cdetails-themes">
              {targets.map((x, i) => (
                <div key={x.id}>
                  {i === 1 && targets[0].id === current && <MenuDivider />}
                  <MenuItem onClick={() => send('addComponentTo', { component: c.id, theme: x.id })}
                    icon={<img className="mthumb" src={thumbUrl(x.id, x.revision, 96, s.tick)} alt="" />}
                    secondaryContent={x.id === current ? tr('theme.in_use') : undefined}>
                    {x.name}
                  </MenuItem>
                </div>
              ))}
            </MenuList>
          </MenuPopover>
        </Menu>
        {item?.state === 'update' && <Button size="sm" shield disabled={!!s.busy} onClick={() => installFlow([item])}>{tr('discover.install_update')}</Button>}
        {c.source !== 'builtin' && <Button size="sm" icon={<Delete16Regular />} disabled={!!s.busy} onClick={remove}>{tr('complib.delete')}</Button>}
      </div>

      <section className="cdetails-sec">
        <h3>{tr('complib.details')}</h3>
        <dl className="facts">
          <dt>{tr('complib.kind')}</dt><dd>{kindName(kindOf(c))}</dd>
          <dt>{tr('complib.source')}</dt><dd>
            {item ? tr('library.tab.workshop') : sourceName(c.source)}
            {item && <button type="button" className="link cdetails-steam" onClick={() => openInSteam('item', item.id)}>{tr('discover.view_in_steam')}</button>}
          </dd>
          {c.author && <><dt>{tr('complib.author')}</dt><dd className="ellipsis">{c.author}</dd></>}
          <dt>{tr('complib.installed')}</dt><dd>{date || tr('complib.installed.builtin')}</dd>
        </dl>
      </section>

      <section className="cdetails-sec">
        <h3>{tr('complib.users')}</h3>
        {users.length ? (
          <div className="cusers">
            {users.map(x => (
              <button key={x.id} type="button" className="cuser" onClick={() => openTheme(x.id)}>
                <img src={thumbUrl(x.id, x.revision, 192, s.tick)} alt="" draggable={false} />
                <span className="ellipsis">{x.name}</span>
              </button>
            ))}
          </div>
        ) : <p className="t-cap">{tr('complib.users.none')}</p>}
      </section>

      {feed && (
        <section className="cdetails-sec">
          <h3>{tr('complib.data')}</h3>
          <div className="cdata">
            <span className="t-cap">{tr('complib.data.body')}</span>
            <Button size="sm" onClick={() => openFeed(c.id)}>{tr('complib.data.open')}</Button>
          </div>
        </section>
      )}

      {lines.length > 0 && (
        <section className="cdetails-sec">
          <h3>{tr('complib.can')}</h3>
          <ul className="ccan">
            {lines.map(x => {
              const parts = x.details.map(d => capabilityDetail(x.id, d));
              const author = byAuthor(x.id);
              // What each detail names (an address, a key); the author's words, all of them, behind
              // the dots, as in the install confirmation. A token's label is no such words.
              const named = parts.map(p => p.what || (author ? '' : p.words)).filter(Boolean);
              const words = author ? parts.filter(p => p.words).map(p => ({ what: p.what, words: p.words })) : [];
              return (
                <li key={x.id}>
                  <span>
                    {tr(`capability.${x.id}` as Key)}
                    {named.length > 0 && <span className="t-cap"> · {joined(named)}</span>}
                    <AuthorWords items={words} />
                  </span>
                  <span className="t-cap">{tr(`capability.${x.id}.detail` as Key)}</span>
                </li>
              );
            })}
          </ul>
        </section>
      )}

      {scripted && (
        <section className="cdetails-sec">
          <h3>{tr('complib.trouble')}</h3>
          {log && <Trouble log={log} />}
          <Button size="sm" onClick={() => openDialog({ kind: 'componentLog', component: c.id, name: c.name })}>{tr('complib.trouble.logs')}</Button>
        </section>
      )}
    </aside>
  );
}

// What a component's scripts last did wrong: the newest crash or timeout its logs record, and a script
// the health files keep from starting.
function Trouble({ log }: { log: ComponentLog }) {
  const crash = log.crash;
  const where = crash ? tr(`complib.log.side.${crash.side}` as Key) : '';
  return (
    <div className="ctrouble">
      {log.backend.disabled && <p className="t-cap warn">{tr('complib.trouble.disabled.backend')}</p>}
      {log.frontend.disabled && <p className="t-cap warn">{tr('complib.trouble.disabled.frontend')}</p>}
      <dl className="facts">
        <dt>{tr('complib.trouble.crash')}</dt>
        <dd>{crash ? `${crash.when} · ${where}` : tr('complib.trouble.none')}</dd>
      </dl>
      {crash && (
        <div className="ccrash">
          <span className="selectable">{crash.why}</span>
          <IconButton size="sm" label={tr('complib.trouble.copy')} icon={<Copy16Regular />}
            onClick={() => copyText(`${crash.when} · ${where}\n${crash.why}`)} />
        </div>
      )}
    </div>
  );
}
