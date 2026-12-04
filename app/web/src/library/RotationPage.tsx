// The rotation's page, under the library's: on the left its lists in the order they hold -- the time
// periods first, the first listed holding where they overlap, then the list for the rest of the time
// -- and on the right the settings of the list chosen: a period's time and days, when the list moves
// on and in which order, and its themes.
import { useState, type CSSProperties, type KeyboardEvent } from 'react';
import { Menu, MenuDivider, MenuItem, MenuItemCheckbox, MenuItemRadio, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, ArrowLeft16Regular, ChevronDown12Regular, Dismiss12Regular, MoreHorizontal16Regular, ReOrderDotsVertical16Regular } from '@fluentui/react-icons';
import { thumbUrl } from '../native';
import {
  addPeriod,
  canRotate,
  global,
  goBack,
  listName,
  listShown,
  openDialog,
  removeFromList,
  removePeriod,
  rotationKey,
  rotationList,
  setList,
  setPeriodsOn,
  setState,
  shapeOf,
  themeOf,
  useStore,
} from '../store';
import { t as tr } from '../i18n';
import type { Rotation, RotationPeriod, ThemeEntry } from '../types';
import { Button, Crumbs, cx, IconButton, Segmented, Select, Switch, TimeInput } from '../ui/controls';
import {
  DAYS,
  dayName,
  daysLabel,
  daysText,
  EVERY_DAY,
  listSummary,
  MAX_PERIODS,
  orderChoices,
  overnight,
  ruleOf,
  themesOf,
  WEEKDAYS,
  WEEKEND,
  whenChoices,
  whenValue,
} from './rotation';

const shapeVars = (id: string) => {
  const s = shapeOf(id);
  return { '--arw': String(s.width), '--arh': String(s.height) } as CSSProperties;
};
const PICTURES = 4;  // pictures a list shows on the left, the rest counted

export function RotationPage() {
  const s = useStore();
  const r = s.lib!.settings.rotation;
  const timed = r.periodsOn && r.periods.length > 0;
  // The periods first, in the order they hold, then the main list.
  const lists = timed ? [...r.periods.map((_, i) => i + 1), 0] : [0];
  const at = lists.includes(s.rotationList) ? s.rotationList : lists[lists.length - 1];
  const pick = (n: number) => setState({ rotationList: n });
  const rows: (HTMLButtonElement | null)[] = [];
  const step = (e: KeyboardEvent, d: number) => {
    e.preventDefault();
    const i = (lists.indexOf(at) + d + lists.length) % lists.length;
    pick(lists[i]);
    rows[i]?.focus();
  };
  return (
    <div className="rotpage">
      <header className="subhead">
        <IconButton size="sm" label={tr('nav.back')} tip={tr('nav.back.tip')} icon={<ArrowLeft16Regular />} onClick={goBack} />
        <Crumbs label={tr('library.rotation.settings')} items={[{ label: tr('nav.library'), go: goBack }, { label: tr('library.rotation.settings') }]} />
        <div className="tools">
          <span id="rotpage-periods" className="t-body">{tr('library.rotation.by_period')}</span>
          <Switch checked={timed} labelledBy="rotpage-periods"
            onChange={on => {
              if (on && !r.periods.length) pick(addPeriod());
              else setPeriodsOn(on);
            }} />
        </div>
      </header>
      <div className="rotbody">
        <div className="rotlists">
          <div className="inner">
            <div role="tablist" aria-orientation="vertical" aria-label={tr('library.rotation.list')}>
              {lists.map((n, i) => {
                const ids = n === 0 ? listShown(0) : themesOf(r, n);
                const themes = ids.map(themeOf).filter((t): t is ThemeEntry => !!t);
                const live = r.on && canRotate(r) && r.active === n;
                return (
                  <button key={n} ref={el => { rows[i] = el; }} type="button" role="tab" id={'rotrow-' + n} aria-selected={at === n} aria-controls="rotpage-panel"
                    tabIndex={at === n ? 0 : -1} className="rotrow" onClick={() => pick(n)}
                    onKeyDown={e => { if (e.key === 'ArrowDown') step(e, 1); else if (e.key === 'ArrowUp') step(e, -1); }}>
                    <span className="words">
                      <span className={cx('nm', n === 0 && timed && 'rest')}>
                        <span>{listName(n)}</span>
                        {live && <span className="tag">{tr('library.rotation.in_force')}</span>}
                      </span>
                      <span className="sum">{listSummary(r, n, ids.length)}</span>
                    </span>
                    <span className="pics">
                      {themes.slice(0, PICTURES).map(t => (
                        <span key={t.id} className="pic" style={shapeVars(t.id)}><img src={thumbUrl(t.id, t.revision, 224, s.tick)} alt="" draggable={false} /></span>
                      ))}
                      {themes.length > PICTURES && <span className="more">+{themes.length - PICTURES}</span>}
                    </span>
                  </button>
                );
              })}
            </div>
            <div className="rotadd">
              <Button size="sm" variant="ghost" quiet icon={<Add16Regular />} disabled={r.periods.length >= MAX_PERIODS} onClick={() => pick(addPeriod())}>
                {tr('library.rotation.add_period')}
              </Button>
            </div>
          </div>
        </div>
        <ListPanel r={r} at={at} count={r.periods.length} onPick={pick} />
      </div>
    </div>
  );
}

// The settings of list `at`.
function ListPanel({ r, at, count, onPick }: { r: Rotation; at: number; count: number; onPick: (n: number) => void }) {
  const s = useStore();
  const [dragging, setDragging] = useState<string | null>(null);
  const period = at > 0 ? r.periods[at - 1] : undefined;
  const rule = ruleOf(r, at);
  const shown = at === 0 ? listShown(0) : themesOf(r, at);
  const themes = shown.map(themeOf).filter((t): t is ThemeEntry => !!t);
  const stored = rotationList(at);
  // The main list shown as the theme in use alone is not a list to take from (store.ts listShown).
  const own = at > 0 || canRotate(r) || stored.length > 1;
  const moveTo = (id: string, to: string | null) => {
    if (id === to) return;
    const ids = stored.filter(t => t !== id);
    const i = to ? ids.indexOf(to) : ids.length;
    ids.splice(i < 0 ? ids.length : i, 0, id);
    if (ids.join(',') !== stored.join(',')) setList(at, ids);
  };
  // Alt+Up and Alt+Down move a theme within the list, as dragging does.
  const nudge = (e: KeyboardEvent, id: string, d: number) => {
    const i = stored.indexOf(id), j = i + d;
    if (i < 0 || j < 0 || j >= stored.length) return;
    e.preventDefault();
    const ids = [...stored];
    [ids[i], ids[j]] = [ids[j], ids[i]];
    setList(at, ids);
  };
  return (
    <aside className="inspector rotpanel" role="tabpanel" id="rotpage-panel" aria-labelledby={'rotrow-' + at}>
      <div className="ihead">
        <div className="top">
          <span className="ititle num">{listName(at)}</span>
          {period && (
            <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
              <MenuTrigger disableButtonEnhancement>
                <IconButton size="sm" label={tr('common.more')} icon={<MoreHorizontal16Regular />} />
              </MenuTrigger>
              <MenuPopover className="menu">
                <MenuList>
                  <MenuItem disabled={at <= 1} onClick={() => { global(rotationKey(at, 'move'), at - 1); onPick(at - 1); }}>{tr('library.rotation.move_up')}</MenuItem>
                  <MenuItem disabled={at >= count} onClick={() => { global(rotationKey(at, 'move'), at + 1); onPick(at + 1); }}>{tr('library.rotation.move_down')}</MenuItem>
                  <MenuDivider />
                  <MenuItem onClick={() => { removePeriod(at); onPick(Math.max(0, at - 1)); }}>{tr('library.rotation.remove_period')}</MenuItem>
                </MenuList>
              </MenuPopover>
            </Menu>
          )}
        </div>
      </div>
      {period && (
        <div className="rotsec">
          <div className="props">
            <span className="plabel">{tr('library.rotation.time')}</span>
            <div className="pctl rottime">
              <TimeInput label={tr('library.rotation.start_time')} value={period.start} onCommit={v => global(rotationKey(at, 'time'), `${v}-${period.end}`)} />
              <span className="t-cap">{tr('library.rotation.time_to')}</span>
              <TimeInput label={tr('library.rotation.end_time')} value={period.end} onCommit={v => global(rotationKey(at, 'time'), `${period.start}-${v}`)} />
              {overnight(period) && <span className="t-cap3">{tr('library.rotation.overnight')}</span>}
            </div>
            <span className="plabel" id="rotpage-days">{tr('library.rotation.days')}</span>
            <div className="pctl"><DaysMenu period={period} at={at} /></div>
          </div>
        </div>
      )}
      {themes.length > 1 && (
        <div className="rotsec">
          <div className="props">
            <span className="plabel">{tr('library.rotation.when')}</span>
            <div className="pctl">
              <div className="pmain">
                <Select size="sm" label={tr('library.rotation.when')} options={whenChoices(r, at)} value={whenValue(rule)}
                  onChange={v => {
                    if (v === 'lock' || v === 'start') global(rotationKey(at, 'trigger'), v);
                    else {
                      global(rotationKey(at, 'minutes'), v);
                      if (rule.trigger !== 'interval') global(rotationKey(at, 'trigger'), 'interval');
                    }
                  }} />
              </div>
            </div>
            <span className="plabel">{tr('library.rotation.order')}</span>
            <div className="pctl">
              <div className="pmain">
                <Segmented label={tr('library.rotation.order')} options={orderChoices()} value={rule.order} onChange={v => global(rotationKey(at, 'order'), v)} />
              </div>
            </div>
          </div>
        </div>
      )}
      <div className="rotsec">
        <h3 id="rotpage-themes">{tr('library.rotation.themes')}</h3>
        {themes.length > 0 && (
          <div className="rotthemes" role="list" aria-labelledby="rotpage-themes">
            {themes.map(t => (
              <div key={t.id} role="listitem" className={cx('rottheme', dragging === t.id && 'dragging')} tabIndex={own && stored.includes(t.id) ? 0 : -1}
                aria-label={t.name} draggable={own && stored.includes(t.id)}
                onKeyDown={e => { if (own && e.altKey && e.key === 'ArrowUp') nudge(e, t.id, -1); else if (own && e.altKey && e.key === 'ArrowDown') nudge(e, t.id, 1); }}
                onDragStart={e => { setDragging(t.id); e.dataTransfer.effectAllowed = 'move'; e.dataTransfer.setData('text/plain', t.id); }}
                onDragEnd={() => setDragging(null)}
                onDragOver={e => { if (dragging) { e.preventDefault(); e.dataTransfer.dropEffect = 'move'; } }}
                onDrop={e => { e.preventDefault(); if (dragging) moveTo(dragging, t.id); setDragging(null); }}>
                {own && stored.includes(t.id) && <ReOrderDotsVertical16Regular className="grip" aria-hidden="true" />}
                <span className="pic" style={shapeVars(t.id)}><img src={thumbUrl(t.id, t.revision, 96, s.tick)} alt="" draggable={false} /></span>
                <span className="ellipsis">{t.name}</span>
                {own && stored.includes(t.id) && (
                  <IconButton size="xs" quiet className="rm" label={tr('library.rotation.remove_named', { name: t.name })} icon={<Dismiss12Regular />}
                    onClick={() => removeFromList(at, t.id)} />
                )}
              </div>
            ))}
          </div>
        )}
        <div>
          <Button size="sm" icon={<Add16Regular />} disabled={themes.length >= s.lib!.themes.length} onClick={() => openDialog({ kind: 'rotation', list: at })}>
            {tr('library.rotation.add')}
          </Button>
        </div>
      </div>
    </aside>
  );
}

// The days a period begins on: every day, weekdays or the weekend at once, or any days one by one.
// A period begins on one day at least.
function DaysMenu({ period, at }: { period: RotationPeriod; at: number }) {
  const preset = period.days === EVERY_DAY ? 'every' : period.days === WEEKDAYS ? 'weekdays' : period.days === WEEKEND ? 'weekend' : '';
  const set = (days: number) => { if (days && days !== period.days) global(rotationKey(at, 'days'), daysText(days)); };
  return (
    <Menu positioning={{ position: 'below', align: 'start', offset: 4 }}
      checkedValues={{ preset: preset ? [preset] : [], days: DAYS.filter((_, i) => period.days & (1 << i)) }}
      onCheckedValueChange={(_, d) => {
        if (d.name === 'preset') set(d.checkedItems[0] === 'every' ? EVERY_DAY : d.checkedItems[0] === 'weekdays' ? WEEKDAYS : WEEKEND);
        else set(DAYS.reduce((bits, day, i) => (d.checkedItems.includes(day) ? bits | (1 << i) : bits), 0));
      }}>
      <MenuTrigger disableButtonEnhancement>
        <button type="button" className="daysbtn" aria-labelledby="rotpage-days" aria-describedby="rotpage-days-now">
          <span id="rotpage-days-now" className="ellipsis">{daysLabel(period.days)}</span>
          <ChevronDown12Regular />
        </button>
      </MenuTrigger>
      <MenuPopover className="menu">
        <MenuList hasCheckmarks>
          <MenuItemRadio name="preset" value="every">{tr('library.rotation.every_day')}</MenuItemRadio>
          <MenuItemRadio name="preset" value="weekdays">{tr('library.rotation.weekdays')}</MenuItemRadio>
          <MenuItemRadio name="preset" value="weekend">{tr('library.rotation.weekend')}</MenuItemRadio>
          <MenuDivider />
          {DAYS.map((day, i) => (
            <MenuItemCheckbox key={day} name="days" value={day} persistOnClick>{dayName(i)}</MenuItemCheckbox>
          ))}
        </MenuList>
      </MenuPopover>
    </Menu>
  );
}
