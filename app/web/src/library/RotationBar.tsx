// The rotation at the foot of the library: one row. The list in force -- its themes in their order,
// the one shown marked, dragged to reorder, one clicked shown at once -- then what comes next, the
// switch that puts the time periods in force, and the way to the rotation's page. Two themes or more
// in a list make it move; one stays. Chosen by hand, a theme no list holds pauses it.
import { useEffect, useState, type CSSProperties } from 'react';
import { Add16Regular, Dismiss12Regular, Settings16Regular } from '@fluentui/react-icons';
import { thumbUrl } from '../native';
import {
  addPeriod,
  apply,
  canRotate,
  global,
  listName,
  listShown,
  openDialog,
  openRotation,
  paused,
  removeFromList,
  rotationList,
  setList,
  setPeriodsOn,
  shapeOf,
  themeOf,
  useStore,
} from '../store';
import { t as tr } from '../i18n';
import type { ThemeEntry } from '../types';
import { Button, cx, IconButton, Switch } from '../ui/controls';
import { NAME, nextStep } from './rotation';

const shapeVars = (id: string) => {
  const s = shapeOf(id);
  return { '--arw': String(s.width), '--arh': String(s.height) } as CSSProperties;
};

export function RotationBar() {
  const s = useStore();
  const r = s.lib!.settings.rotation;
  const [now, setNow] = useState(() => Date.now());
  const [dragging, setDragging] = useState<string | null>(null);
  useEffect(() => {
    const timer = window.setInterval(() => setNow(Date.now()), 20000);
    return () => window.clearInterval(timer);
  }, []);
  const moving = canRotate(r);
  const stopped = paused(r);
  const timed = r.periodsOn && r.periods.length > 0;
  // With nothing to move through, the main list is the theme in use alone (store.ts listShown).
  const at = moving ? r.active : 0;
  const themes = listShown(at).map(themeOf).filter((t): t is ThemeEntry => !!t);
  const stored = rotationList(at);
  const own = moving && themes.length > 1;  // the themes shown are the list itself, to reorder and take from
  const current = s.lib!.current;
  const next = r.upcoming.length ? themeOf(r.upcoming[0]) : undefined;
  const [before, after] = nextStep(r, now, next?.name ?? '').split(NAME);
  const moveTo = (id: string, to: string | null) => {
    if (id === to) return;
    const ids = stored.filter(t => t !== id);
    const i = to ? ids.indexOf(to) : ids.length;
    ids.splice(i < 0 ? ids.length : i, 0, id);
    if (ids.join(',') !== stored.join(',')) setList(at, ids);
  };
  const full = themes.length >= s.lib!.themes.length;
  return (
    <section className="rotbar" aria-labelledby="rotbar-name">
      <div className="dockin">
        <h2 id="rotbar-name">
          {tr('library.rotation')}
          {timed && moving && <span className="t2">{listName(at)}</span>}
        </h2>
        {themes.length > 0 && (
          <div className={cx('rotstrip', stopped && 'paused')} role="list" aria-label={tr('library.rotation.list')}>
            {themes.map(t => (
              <div key={t.id} role="listitem" className={cx('rotitem', dragging === t.id && 'dragging')} style={shapeVars(t.id)}
                draggable={own} onDragStart={e => { setDragging(t.id); e.dataTransfer.effectAllowed = 'move'; e.dataTransfer.setData('text/plain', t.id); }}
                onDragEnd={() => setDragging(null)}
                onDragOver={e => { if (dragging) { e.preventDefault(); e.dataTransfer.dropEffect = 'move'; } }}
                onDrop={e => { e.preventDefault(); if (dragging) moveTo(dragging, t.id); setDragging(null); }}>
                <button type="button" className={cx('rotthumb', !stopped && t.id === current && 'now')} title={t.name}
                  aria-label={tr('library.rotation.show_named', { name: t.name })} aria-current={!stopped && t.id === current ? 'true' : undefined}
                  onClick={() => { if (stopped || t.id !== current) apply(t.id); }}>
                  <img src={thumbUrl(t.id, t.revision, 128, s.tick)} alt="" draggable={false} />
                </button>
                {own && (
                  <IconButton size="xs" className="rm" label={tr('library.rotation.remove_named', { name: t.name })} icon={<Dismiss12Regular />}
                    onClick={() => removeFromList(at, t.id)} />
                )}
              </div>
            ))}
          </div>
        )}
        {themes.length > 1 ? (
          <IconButton size="sm" quiet label={tr('library.rotation.add')} icon={<Add16Regular />} disabled={full}
            onClick={() => openDialog({ kind: 'rotation', list: at })} />
        ) : (
          <Button size="sm" variant="ghost" quiet icon={<Add16Regular />} disabled={full} onClick={() => openDialog({ kind: 'rotation', list: at })}>
            {tr('library.rotation.add')}
          </Button>
        )}
        <div className="rotstatus" role="status">
          {stopped ? (
            <>
              <span className="say">{tr('library.rotation.paused')}</span>
              <Button size="sm" onClick={() => global('rotation.on', true)}>{tr('library.rotation.resume')}</Button>
            </>
          ) : before || after ? (
            <span className="say">{before}{after !== undefined && <b>{next?.name}</b>}{after}</span>
          ) : null}
        </div>
        <div className="rotright">
          <span id="rotbar-periods">{tr('library.rotation.by_period')}</span>
          <Switch checked={timed} labelledBy="rotbar-periods"
            onChange={on => {
              // The first period is added on the rotation's page, where it is set.
              if (on && !r.periods.length) openRotation(addPeriod());
              else setPeriodsOn(on);
            }} />
          <IconButton size="sm" label={tr('library.rotation.settings')} icon={<Settings16Regular />} onClick={() => openRotation()} />
        </div>
      </div>
    </section>
  );
}
