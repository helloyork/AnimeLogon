// On a theme's page, in place of the adjustments: the components to add, found by name and narrowed
// to a kind, listed by kind. The one pointed at shows, faded, on the stage where it would go (Canvas);
// a click adds it there, and one dragged onto the stage goes where it is dropped. Back, Esc or adding
// one brings the adjustments back.
import { useEffect, useMemo, useState } from 'react';
import { ArrowLeft16Regular, Search16Regular } from '@fluentui/react-icons';
import { t as tr, tn } from '../i18n';
import { send } from '../native';
import { pv } from '../preview';
import { addComponent, getState, setState, setTab, useStore } from '../store';
import { Button, IconButton, Select } from '../ui/controls';
import { byKind, byline, ComponentPicture, type Filter, KINDS, kindName, kindOf, matches, passes, sorted } from '../components/shared';

// What a drag from the list carries: the component's id.
export const DRAG_TYPE = 'application/x-animelogon-component';

export function AddPanel() {
  const s = useStore();
  const all = s.lib!.components;
  const room = s.open?.room ?? 0;
  const [query, setQuery] = useState('');
  const [filter, setFilter] = useState<Filter>('all');
  const groups = useMemo(() => byKind(sorted(all.filter(c => passes(c, filter) && matches(c, query)), 'default')), [all, filter, query]);
  const back = () => setState({ adding: false, addHover: null });

  // Under every layer of a project's picture, the one pointed at is shown there: the stage is divided under the lowest
  // layer while the list is open (host.cpp Divided), as it is once one is added.
  const under = s.addUnder && !!s.project;
  useEffect(() => {
    if (!under) return;
    send('addingUnder', { on: true, seq: ++pv.seq });
    return () => send('addingUnder', { on: false, seq: ++pv.seq });
  }, [under]);

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Escape' || getState().dialogs.length || document.querySelector('[role="listbox"]')) return;
      e.preventDefault();
      back();
    };
    document.addEventListener('keydown', key);
    return () => document.removeEventListener('keydown', key);
  }, []);

  const kinds = [...KINDS, 'other'].filter(k => all.some(c => kindOf(c) === k));
  return (
    <aside className="inspector addpanel" aria-label={tr('inspector.add')}>
      <div className="addpanel-head">
        <IconButton size="sm" label={tr('nav.back')} icon={<ArrowLeft16Regular />} onClick={back} />
        <h2 className="ttl">{tr(s.addUnder ? 'inspector.add_under' : 'inspector.add')}</h2>
        <span className="t-cap">{tn('add.room', room)}</span>
      </div>
      <div className="addpanel-find">
        <label className="field sm">
          <Search16Regular />
          {/* Typing starts at once: the panel is opened to find something. */}
          <input type="search" autoFocus aria-label={tr('complib.search')} placeholder={tr('complib.search')} value={query} spellCheck={false}
            onChange={e => setQuery(e.currentTarget.value)} />
        </label>
        <Select size="sm" label={tr('add.kind')} value={filter} onChange={setFilter}
          options={[{ value: 'all', label: tr('add.all') }, ...(all.some(c => c.users.length) ? [{ value: 'used', label: tr('complib.used') }] : []),
            ...kinds.map(k => ({ value: 'kind:' + k, label: kindName(k) }))]} />
      </div>
      <div className="addpanel-list" onPointerLeave={() => setState({ addHover: null })}>
        {groups.length ? groups.map(([kind, list]) => (
          <section key={kind}>
            <h3 className="addpanel-kind">{kindName(kind)}</h3>
            {list.map(c => (
              <button key={c.id} type="button" className="arow" draggable={room > 0} disabled={room <= 0}
                onPointerEnter={() => setState({ addHover: c.id })}
                onFocus={() => setState({ addHover: c.id })}
                onDragStart={e => { e.dataTransfer.setData(DRAG_TYPE, c.id); e.dataTransfer.effectAllowed = 'copy'; setState({ addHover: null }); }}
                onClick={() => addComponent(c.id)}>
                <ComponentPicture c={c} />
                <span className="words">
                  <span className="ellipsis">{c.name}</span>
                  <small className="ellipsis">{byline(c)}</small>
                </span>
              </button>
            ))}
          </section>
        )) : <p className="addpanel-empty">{query.trim() ? tr('complib.none_found', { q: query.trim() }) : tr('complib.none_here')}</p>}
      </div>
      <div className="addpanel-foot">
        {/* A file dialog, then the administrator's approval; the component is added to this theme. */}
        <Button size="sm" variant="ghost" shield disabled={!!s.busy || room <= 0} onClick={() => { back(); send('importComponent', { add: true }); }}>{tr('add.import')}</Button>
        <Button size="sm" variant="ghost" onClick={() => { back(); setTab('components'); }}>{tr('add.manage')}</Button>
      </div>
    </aside>
  );
}
