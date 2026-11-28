// The theme library: the theme in use, large, then every theme. A click on a theme puts it in use.
// The rotation's bar stays at the foot of the window, under the page that scrolls.
import { useEffect, useLayoutEffect, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger, useRestoreFocusTarget } from '@fluentui/react-components';
import { Add16Regular, ArrowUp16Regular, ChevronDown16Regular, ChevronUp16Regular, Delete16Regular, Dismiss12Regular, Edit16Regular, MoreHorizontal16Regular, Play16Regular, Warning16Regular } from '@fluentui/react-icons';
import { UacShield } from '../icons';
import { SceneFrames, WallpaperVideo } from '../media';
import { ARRIVE, calm, LEAVE } from '../motion';
import { layerUrl, send, thumbUrl } from '../native';
import { motion } from '../preview';
import {
  addToRotation,
  applyFlow,
  canRotate,
  copyFlow,
  deleteFlow,
  displayName,
  global,
  importFlow,
  inRotation,
  kindName,
  openDialog,
  openTheme,
  periodLabel,
  perMonitor,
  placeOf,
  removeFromList,
  removePeriod,
  removeFromRotation,
  renameFlow,
  resetFlow,
  rotationKey,
  screenTheme,
  setList,
  setState,
  shapeOf,
  switchOn,
  themeOf,
  usedOn,
  useStore,
} from '../store';
import { list, t as tr, tn, type Key } from '../i18n';
import type { Rotation as RotationSettings, RotationPeriod, ThemeEntry } from '../types';
import { Button, cx, IconButton, Select, Switch, TimeInput, type Choice } from '../ui/controls';
import { setLibraryTab, useSteam } from '../steam/state';
import { WorkshopShelf } from '../steam/WorkshopShelf';

const shapeVars = (id: string) => {
  const s = shapeOf(id);
  return { '--arw': String(s.width), '--arh': String(s.height) } as CSSProperties;
};

const moving = (t: ThemeEntry) => t.wallpaperKind === 'video' || (t.wallpaperKind === 'scene' && !t.sceneStatic);

export function LibraryPage() {
  const s = useStore();
  const restoreFocus = useRestoreFocusTarget();
  const lib = s.lib!;
  const others = list(s.env.others.filter(o => o.on).map(o => o.name));
  return (
    <>
      <main className="scroll">
        <div className="page">
          <div className="pagehead">
            <h1 className="t-title">{tr('library.title')}</h1>
            <div className="actions">
              {/* Asks what to import first; the administrator's approval comes after that choice. The
                  focus comes back here when the question is closed. One import runs at a time: not
                  offered while one does (the busy bar is up). */}
              <Button {...restoreFocus} disabled={!!s.busy} onClick={() => importFlow()}>{tr('library.import')}</Button>
              <Button icon={<Add16Regular />} onClick={() => openDialog({ kind: 'newTheme' })}>{tr('library.new')}</Button>
            </div>
          </div>
          {!s.env.installed && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{tr('library.not_installed')}</span>
            </div>
          )}
          {s.env.installed && !s.env.on && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{others ? tr('library.off_others', { names: others }) : tr('library.off')}</span>
              <Button size="sm" shield onClick={switchOn}>{tr('library.turn_on')}</Button>
            </div>
          )}
          {s.env.installed && s.env.on && others && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{tr('library.both_on', { names: others })}</span>
              <Button size="sm" shield onClick={() => send('switch', { on: true })}>{tr('library.turn_off_others', { names: others })}</Button>
            </div>
          )}
          {s.env.installed && s.env.library.away && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{tr('library.away', { dir: s.env.library.dir })}</span>
            </div>
          )}
          {perMonitor() ? <Screens /> : <Current />}
          {s.env.steam ? <WithWorkshop /> : (
            <>
              <div className="sechead">
                <h2 className="t-h">{tr('library.mine')}</h2>
              </div>
              <div className="grid">
                {lib.themes.map(t => <ThemeCard key={t.id} theme={t} />)}
              </div>
            </>
          )}
        </div>
      </main>
      <RotationDock />
    </>
  );
}

// In the Steam edition the themes share the section with the Workshop's items subscribed to:
// two tabs, the themes first.
function WithWorkshop() {
  const s = useStore();
  const steam = useSteam();
  const tabs: ['themes' | 'workshop', string][] = [['themes', tr('library.mine')], ['workshop', tr('library.tab.workshop')]];
  return (
    <>
      <div className="sechead">
        <div className="subtabs" role="tablist" aria-label={tr('library.sections')}>
          {tabs.map(([tab, name]) => (
            <button key={tab} type="button" role="tab" id={'lib-tab-' + tab} aria-selected={steam.libraryTab === tab} aria-controls={'lib-panel-' + tab}
              tabIndex={steam.libraryTab === tab ? 0 : -1} className={cx(steam.libraryTab === tab && 'on')} onClick={() => setLibraryTab(tab)}
              onKeyDown={e => {
                if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return;
                e.preventDefault();
                const other = tab === 'themes' ? 'workshop' : 'themes';
                setLibraryTab(other);
                document.getElementById('lib-tab-' + other)?.focus();
              }}>
              {name}
            </button>
          ))}
        </div>
      </div>
      <div role="tabpanel" id={'lib-panel-' + steam.libraryTab} aria-labelledby={'lib-tab-' + steam.libraryTab}>
        {steam.libraryTab === 'workshop' ? <WorkshopShelf /> : (
          <div className="grid">
            {s.lib!.themes.map(t => <ThemeCard key={t.id} theme={t} />)}
          </div>
        )}
      </div>
    </>
  );
}

// What the shown picture is made of: the still, then over it the wallpaper playing and the
// components drawn alone, when the wallpaper moves and motion is wanted.
export function ThemePicture({ t, width, playing }: { t: ThemeEntry; width: number; playing: boolean }) {
  const s = useStore();
  const play = playing && motion() && moving(t);
  return (
    <>
      <img src={thumbUrl(t.id, t.revision, width, s.tick)} alt="" draggable={false} />
      {play && t.wallpaperKind === 'video' && <WallpaperVideo key={t.wallpaperRef} wallpaper={t.wallpaperRef} fit={t.fit} brightness={t.brightness} blur={t.blur} crossfade={t.crossfade} />}
      {play && t.wallpaperKind === 'scene' && <SceneFrames theme={t.id} width={width} moving />}
      {play && s.lib!.settings.components && <img src={layerUrl(t.id, t.revision, width, s.tick)} alt="" draggable={false} />}
    </>
  );
}

function Current() {
  const s = useStore();
  const t = themeOf(s.lib!.current);
  if (!t) return null;
  const meta = s.lib!.wallpapers.find(w => w.id === t.wallpaperRef)?.meta;
  const showComponents = s.lib!.settings.components;
  const rotating = s.lib!.settings.rotation.on;
  return (
    <section className="hero" aria-label={tr('library.current')}>
      <div className="shot" style={shapeVars(t.id)}>
        <ThemePicture t={t} width={1280} playing />
      </div>
      <div className="info">
        <span className="t-cap3">{tr(rotating ? 'library.current_rotating' : 'library.current')}</span>
        <h2 className="name ellipsis">{t.name}</h2>
        <dl className="facts">
          <dt>{tr('library.fact.wallpaper')}</dt>
          <dd>
            <div className="ellipsis">{t.wallpaper}</div>
            {meta && <div className="t-cap ellipsis num">{meta}</div>}
          </dd>
          <dt>{tr('library.fact.components')}</dt>
          <dd className="ellipsis">{showComponents ? t.summary : tr('library.fact.components_off')}</dd>
          {t.author && !t.builtIn && (
            <>
              <dt>{tr('library.fact.author')}</dt>
              <dd className="ellipsis">{t.author}</dd>
            </>
          )}
        </dl>
        <div className="acts">
          <Button variant="primary" icon={<Edit16Regular />} onClick={() => openTheme(t.id)}>{tr('theme.customize')}</Button>
          <Button icon={<Play16Regular />} onClick={() => setState({ lock: { theme: t.id } })}>{tr('theme.lock_preview')}</Button>
        </div>
      </div>
    </section>
  );
}

// A theme for each display: each display's picture, with the theme it shows.
function Screens() {
  const s = useStore();
  const showOn = (primary: boolean) => s.lib!.settings.componentDisplays === 'all' || primary;
  return (
    <section aria-label={tr('library.current')}>
      <div className="sechead first">
        <h2 className="t-h">{tr('library.current')}</h2>
      </div>
      <div className="screens">
        {s.env.monitors.map(m => {
          const t = themeOf(screenTheme(m.key));
          if (!t) return null;
          return (
            <figure key={m.key} className="screen">
              <button type="button" className="shot" style={{ '--arw': String(m.width), '--arh': String(m.height) } as CSSProperties}
                aria-label={tr('theme.customize_named', { name: t.name })} onClick={() => openTheme(t.id)}>
                <img src={thumbUrl(t.id, t.revision, 640, s.tick)} alt="" draggable={false} />
              </button>
              <figcaption>
                <span className="ellipsis">{t.name}</span>
                <span className="t-cap3 ellipsis">{displayName(m) + ' · ' + placeOf(m) + (showOn(m.primary) ? '' : ' · ' + tr('library.no_components'))}</span>
              </figcaption>
            </figure>
          );
        })}
      </div>
    </section>
  );
}

// When a list of the rotation moves on: every few minutes or hours, every day, after each lock, or
// only as its period begins.
const MINUTES = [5, 10, 15, 30, 60, 120, 180, 360, 720, 1440];
const everyLabel = (m: number) =>
  m === 1440 ? tr('library.rotation.every_day') : m % 60 === 0 ? tn('library.rotation.every_hours', m / 60) : tn('library.rotation.every_minutes', m);
// How list `n` moves on (0 the main list, n the n-th period), and what it holds.
function ruleOf(r: RotationSettings, n: number) {
  const p = n > 0 ? r.periods[n - 1] : undefined;
  return p ? { trigger: p.trigger, minutes: p.minutes, order: p.order } : { trigger: r.trigger, minutes: r.minutes, order: r.order };
}
const themesOf = (r: RotationSettings, n: number) => (n > 0 ? r.periods[n - 1]?.themes ?? [] : r.themes);
function whenChoices(r: RotationSettings, n: number): Choice[] {
  const rule = ruleOf(r, n);
  const minutes = MINUTES.includes(rule.minutes) ? MINUTES : [...MINUTES, rule.minutes].sort((a, b) => a - b);  // one set by hand
  // Waiting for the period to begin means something once there are periods.
  const start = n > 0 || r.periods.length > 0 || rule.trigger === 'start'
    ? [{ value: 'start', label: tr(n > 0 ? 'library.rotation.every_start' : 'library.rotation.every_start_rest') }]
    : [];
  return [...start, ...minutes.map(m => ({ value: String(m), label: everyLabel(m) })), { value: 'lock', label: tr('library.rotation.every_lock') }];
}

// Times of day as settings.ini writes them, HH:MM, and the days of the week as it counts them,
// Monday first.
const hhmm = (m: number) => `${String(Math.floor(m / 60)).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`;
const minutesOf = (t: string) => Number(t.slice(0, 2)) * 60 + Number(t.slice(3, 5));
const DAYS = ['mon', 'tue', 'wed', 'thu', 'fri', 'sat', 'sun'] as const;
const dayName = (i: number) => tr(`library.rotation.day.${DAYS[i]}` as Key);
const EVERY_DAY = 0x7f, WEEKDAYS = 0x1f, WEEKEND = 0x60;
const MAX_PERIODS = 24;  // kRotationPeriodMax in settings.h
function daysLabel(days: number) {
  if (days === EVERY_DAY) return tr('library.rotation.every_day');
  if (days === WEEKDAYS) return tr('library.rotation.weekdays');
  if (days === WEEKEND) return tr('library.rotation.weekend');
  return list(DAYS.map((_, i) => i).filter(i => days & (1 << i)).map(dayName));
}
const daysText = (days: number) => DAYS.filter((_, i) => days & (1 << i)).join(',');

// Which list holds minute `m` of a day that is weekday `day` (0 Monday), as rotation.h decides: the
// first period with themes whose round begun that day, or the day before, holds it.
function listAt(periods: RotationPeriod[], day: number, m: number) {
  for (let i = 0; i < periods.length; i++) {
    const p = periods[i];
    if (!p.themes.length) continue;
    const s = minutesOf(p.start), e = minutesOf(p.end);
    const length = e > s ? e - s : e + 1440 - s;
    if (p.days & (1 << day) && m >= s && m < s + length) return i + 1;
    if (p.days & (1 << ((day + 6) % 7)) && m < s + length - 1440) return i + 1;
  }
  return 0;
}

// When a change comes, in a few words: 18:00, tomorrow 06:00, Saturday 06:00.
function whenText(at: number, now: number) {
  const d = new Date(at), today = new Date(now);
  const time = hhmm(d.getHours() * 60 + d.getMinutes());
  const days = Math.round((new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime() -
    new Date(today.getFullYear(), today.getMonth(), today.getDate()).getTime()) / 86400000);
  if (days <= 0) return tr('library.rotation.when_today', { time });
  if (days === 1) return tr('library.rotation.when_tomorrow', { time });
  return tr('library.rotation.when_day', { day: dayName((d.getDay() + 6) % 7), time });
}
function changeText(r: RotationSettings, now: number) {
  const when = whenText(r.change.at, now);
  const p = r.change.list > 0 ? r.periods[r.change.list - 1] : undefined;
  return p ? tr('library.rotation.change_to_period', { when, period: periodLabel(p) }) : tr('library.rotation.change_to_rest', { when });
}

// What the rotation will do next, in a few words: the list in force moving on by its interval or at
// the next lock, or the next change of list when that comes first. Before the logon screen has
// counted any time (just turned on), how often it moves on.
function rotationStatus(r: RotationSettings, now: number) {
  if (!canRotate(r)) return tr('library.rotation.need_two');
  if (!r.on) {
    const themes = new Set([...r.themes, ...r.periods.flatMap(p => p.themes)]).size;
    const count = tn('library.rotation.count', themes);
    return r.periods.length ? count + ' · ' + tn('library.rotation.periods_count', r.periods.length) : count;
  }
  const rule = ruleOf(r, r.active);
  const moves = themesOf(r, r.active).length >= 2 && rule.trigger !== 'start';
  let own = '';
  if (moves && rule.trigger === 'lock') own = tr('library.rotation.next_lock');
  else if (moves && !r.next) own = everyLabel(rule.minutes);
  else if (moves) {
    const minutes = Math.ceil((r.next - now) / 60000);
    own = minutes <= 1 ? tr('library.rotation.next_soon') : tn('library.rotation.next_in', minutes);
  }
  // A change of list that comes before the interval is up is what happens next.
  const change = r.change.at > 0 ? changeText(r, now) : '';
  if (change && moves && rule.trigger === 'interval' && r.next && r.change.at <= r.next) return change;
  return [own, change].filter(Boolean).join(' · ') || tr('library.rotation.steady');
}

// Whether the rotation's bar is open is kept for the next time the window opens; the page's own
// storage may be missing or refused, and then it starts closed.
const DOCK_KEY = 'library.rotation.open';
let dockOpen: boolean | null = null;
function wasOpen() {
  if (dockOpen === null) {
    try { dockOpen = localStorage.getItem(DOCK_KEY) === '1'; } catch { dockOpen = false; }
  }
  return dockOpen;
}
function keepOpen(open: boolean) {
  dockOpen = open;
  try { localStorage.setItem(DOCK_KEY, open ? '1' : '0'); } catch { /* kept until the window closes */ }
}

// Today from midnight to midnight: where the list picked holds, where the other periods do, and now.
function DayRuler({ periods, at, now }: { periods: RotationPeriod[]; at: number; now: number }) {
  const d = new Date(now);
  const day = (d.getDay() + 6) % 7;
  // Only where a period begins or ends can the list change.
  const cuts = [...new Set([0, 1440, ...periods.flatMap(p => [minutesOf(p.start), minutesOf(p.end)])])].sort((a, b) => a - b);
  const runs: { from: number; to: number; n: number }[] = [];
  for (let i = 0; i + 1 < cuts.length; i++) {
    const n = listAt(periods, day, cuts[i]);
    const last = runs[runs.length - 1];
    if (last && last.n === n) last.to = cuts[i + 1];
    else runs.push({ from: cuts[i], to: cuts[i + 1], n });
  }
  return (
    <div className="rotruler" aria-hidden="true">
      <div className="track">
        {runs.filter(x => x.n !== 0 || at === 0).map(x => (
          <span key={x.from} className={cx('run', x.n === at && 'sel')} style={{ left: (x.from / 1440) * 100 + '%', width: ((x.to - x.from) / 1440) * 100 + '%' }} />
        ))}
        <span className="now" style={{ left: ((d.getHours() * 60 + d.getMinutes()) / 1440) * 100 + '%' }} />
      </div>
      <div className="ticks t-cap3"><span>0</span><span>6</span><span>12</span><span>18</span><span>24</span></div>
    </div>
  );
}

// The rotation, at the foot of the library. Closed, a status bar: the switch, when it moves on,
// and the themes that come next in their order, then the next change of period. Open, the lists
// above that bar -- the main list and the time periods as tabs, today's day drawn beside them; a
// period's time and days; the themes of the list picked in their order, dragged to reorder, the one
// shown marked -- and the bar holds when the list picked moves on and in which order. The theme in
// use is the one it has got to (library.current).
function RotationDock() {
  const s = useStore();
  const r = s.lib!.settings.rotation;
  const [open, setOpen] = useState(wasOpen);
  const [now, setNow] = useState(() => Date.now());
  const [dragging, setDragging] = useState<string | null>(null);
  // The list picked: 0 the main list, n the n-th period. It starts on the one in force.
  const [picked, setPicked] = useState(() => r.active);
  const at = Math.min(picked, r.periods.length);
  const period = at > 0 ? r.periods[at - 1] : undefined;
  const rule = ruleOf(r, at);
  const themes = themesOf(r, at).map(themeOf).filter((t): t is ThemeEntry => !!t);
  const upcoming = r.upcoming.map(themeOf).filter((t): t is ThemeEntry => !!t);
  const brings = r.change.at > 0 ? themeOf(r.change.theme) : undefined;
  const body = useRef<HTMLDivElement>(null);
  const tabs = useRef<(HTMLButtonElement | null)[]>([]);
  const want = useRef(open);
  const fold = useRef<Animation | null>(null);
  const arrived = useRef(false);
  useEffect(() => {
    const timer = window.setInterval(() => setNow(Date.now()), 20000);
    return () => window.clearInterval(timer);
  }, []);
  // Opening unfolds the list upwards; the window opening with the bar open does not.
  useLayoutEffect(() => {
    if (!arrived.current) { arrived.current = true; return; }
    const el = body.current;
    if (!open || !el || calm()) return;
    const a = el.animate([{ height: '0px' }, { height: el.offsetHeight + 'px' }], { duration: 200, easing: ARRIVE });
    fold.current = a;
    a.onfinish = () => { if (fold.current === a) fold.current = null; };
  }, [open]);
  const toggle = () => {
    const next = !want.current;
    want.current = next;
    keepOpen(next);
    fold.current?.finish();
    const el = body.current;
    if (next) setPicked(r.active);
    if (next || !el || calm()) return setOpen(next);
    // Closing folds the list away first, then takes it out.
    const a = el.animate([{ height: el.offsetHeight + 'px' }, { height: '0px' }], { duration: 150, easing: LEAVE });
    fold.current = a;
    a.onfinish = () => {
      if (fold.current === a) fold.current = null;
      if (!want.current) setOpen(false);
    };
  };
  const moveTo = (id: string, before: string | null) => {
    if (id === before) return;
    const was = themesOf(r, at);
    const ids = was.filter(t => t !== id);
    const to = before ? ids.indexOf(before) : ids.length;
    ids.splice(to < 0 ? ids.length : to, 0, id);
    if (ids.join(',') !== was.join(',')) setList(at, ids);
  };
  // A new period begins where the last one ends (in the evening when it is the first) and lasts
  // half a day, so two make a day and a night.
  const addPeriod = () => {
    const last = r.periods[r.periods.length - 1];
    const start = last ? last.end : '18:00';
    global('rotation.period.add', `${start}-${hhmm((minutesOf(start) + 720) % 1440)}`);
    setPicked(r.periods.length + 1);
  };
  const pickTab = (n: number) => {
    setPicked(n);
    tabs.current[n]?.focus();
  };
  const going = r.on && canRotate(r);
  const lists = [0, ...r.periods.map((_, i) => i + 1)];
  const overnight = !!period && period.end !== '00:00' && minutesOf(period.end) < minutesOf(period.start);
  const activeRule = ruleOf(r, r.active);
  const activeMoves = themesOf(r, r.active).length >= 2 && activeRule.trigger !== 'start';
  return (
    <section className={cx('rotdock', open && 'open', going && 'on')} aria-labelledby="rotdock-name">
      {open && (
        <div className="dockbody" id="rotdock-list" ref={body}>
          <div className="dockin">
            <div className="rothead">
              <div className="rottabs" role="tablist" aria-label={tr('library.rotation.lists')}>
                {lists.map(n => {
                  const p = n > 0 ? r.periods[n - 1] : undefined;
                  const count = tn('library.rotation.count', themesOf(r, n).length);
                  return (
                    <button key={n} ref={el => { tabs.current[n] = el; }} type="button" role="tab" id={'rottab-' + n} aria-selected={at === n}
                      aria-controls="rotdock-panel" tabIndex={at === n ? 0 : -1} className={cx('rottab', at === n && 'on', p && !p.themes.length && 'idle')}
                      onClick={() => setPicked(n)}
                      onKeyDown={e => {
                        if (e.key === 'ArrowRight') { e.preventDefault(); pickTab((n + 1) % lists.length); }
                        else if (e.key === 'ArrowLeft') { e.preventDefault(); pickTab((n + lists.length - 1) % lists.length); }
                      }}>
                      <span className="nm">
                        {p ? periodLabel(p) : tr(r.periods.length ? 'library.rotation.rest' : 'library.rotation.all_day')}
                        {going && r.active === n && <span className="live"><span className="vh">{tr('library.rotation.in_force')}</span></span>}
                      </span>
                      <span className="t-cap3 sub">{p ? daysLabel(p.days) + ' · ' + count : count}</span>
                    </button>
                  );
                })}
              </div>
              <Button size="sm" quiet icon={<Add16Regular />} disabled={r.periods.length >= MAX_PERIODS} onClick={addPeriod}>
                {tr('library.rotation.add_period')}
              </Button>
              {r.periods.length > 0 && <DayRuler periods={r.periods} at={at} now={now} />}
            </div>
            <div className="rotpanel" role="tabpanel" id="rotdock-panel" aria-labelledby={'rottab-' + at}>
              {period && (
                <div className="rotperiod">
                  <div className="rotfield">
                    <span className="t-cap">{tr('library.rotation.time')}</span>
                    <TimeInput label={tr('library.rotation.start_time')} value={period.start}
                      onCommit={v => global(rotationKey(at, 'time'), `${v}-${period.end}`)} />
                    <span className="t-cap">{tr('library.rotation.time_to')}</span>
                    <TimeInput label={tr('library.rotation.end_time')} value={period.end}
                      onCommit={v => global(rotationKey(at, 'time'), `${period.start}-${v}`)} />
                    {overnight && <span className="t-cap3 rothint">{tr('library.rotation.overnight')}</span>}
                  </div>
                  <div className="rotfield">
                    <span className="t-cap" id="rotdays-name">{tr('library.rotation.days')}</span>
                    <div className="seg rotdays" role="group" aria-labelledby="rotdays-name">
                      {DAYS.map((d, i) => (
                        <button key={d} type="button" aria-pressed={!!(period.days & (1 << i))}
                          // A period begins on one day at least.
                          onClick={() => { const next = period.days ^ (1 << i); if (next) global(rotationKey(at, 'days'), daysText(next)); }}>
                          {dayName(i)}
                        </button>
                      ))}
                    </div>
                  </div>
                  <div className="rotacts">
                    <IconButton size="sm" quiet label={tr('library.rotation.move_up')} tip={tr('library.rotation.priority')} icon={<ArrowUp16Regular />}
                      disabled={at <= 1} onClick={() => { global(rotationKey(at, 'move'), at - 1); setPicked(at - 1); }} />
                    <Button size="sm" quiet icon={<Delete16Regular />} onClick={() => { removePeriod(at); setPicked(at - 1); }}>
                      {tr('library.rotation.remove_period')}
                    </Button>
                  </div>
                </div>
              )}
              {!themes.length && (
                <p className="t-cap rotempty">
                  {tr(period ? 'library.rotation.period_empty' : r.periods.length ? 'library.rotation.rest_empty' : 'library.rotation.empty')}
                </p>
              )}
              <div className="rotlist" role="list" aria-label={tr('library.rotation.list')}>
                {themes.map((t, i) => (
                  <div key={t.id} role="listitem" className={cx('rotitem', going && at === r.active && t.id === s.lib!.current && 'now', dragging === t.id && 'dragging')}
                    draggable onDragStart={e => { setDragging(t.id); e.dataTransfer.effectAllowed = 'move'; e.dataTransfer.setData('text/plain', t.id); }}
                    onDragEnd={() => setDragging(null)}
                    onDragOver={e => { if (dragging) { e.preventDefault(); e.dataTransfer.dropEffect = 'move'; } }}
                    onDrop={e => { e.preventDefault(); if (dragging) moveTo(dragging, t.id); setDragging(null); }}>
                    <div className="thumb" style={shapeVars(t.id)}>
                      <img src={thumbUrl(t.id, t.revision, 296, s.tick)} alt="" draggable={false} />
                    </div>
                    <div className="rotmeta">
                      <span className="num t-cap3">{i + 1}</span>
                      <span className="ellipsis">{t.name}</span>
                      <IconButton size="xs" quiet className="rm" label={tr('library.rotation.remove_named', { name: t.name })} icon={<Dismiss12Regular />}
                        onClick={() => removeFromList(at, t.id)} />
                    </div>
                  </div>
                ))}
                <button type="button" className="rotadd" disabled={themes.length >= s.lib!.themes.length}
                  onDragOver={e => { if (dragging) e.preventDefault(); }} onDrop={e => { e.preventDefault(); if (dragging) moveTo(dragging, null); setDragging(null); }}
                  onClick={() => openDialog({ kind: 'rotation', list: at })}>
                  <Add16Regular />
                  <span>{tr('library.rotation.add')}</span>
                </button>
              </div>
            </div>
          </div>
        </div>
      )}
      {/* A click on the bar where nothing in it can be pressed opens or closes it too. */}
      <div className="dockbar" onClick={e => { if (!(e.target as Element).closest('button, input, .fui-Dropdown')) toggle(); }}>
        <div className="dockin">
          <h2 className="dockname" id="rotdock-name">{tr('library.rotation')}</h2>
          <Switch checked={r.on} disabled={!r.on && !canRotate(r)} labelledBy="rotdock-name" onChange={on => global('rotation.on', on)} />
          <span className="t-cap dockstatus" role="status">{rotationStatus(r, now)}</span>
          {open ? (
            <div className="rotctl">
              <label className="rotfield">
                <span className="t-cap">{tr('library.rotation.when')}</span>
                <Select size="sm" label={tr('library.rotation.when')} options={whenChoices(r, at)}
                  value={rule.trigger === 'interval' ? String(rule.minutes) : rule.trigger}
                  onChange={v => {
                    if (v === 'lock' || v === 'start') global(rotationKey(at, 'trigger'), v);
                    else {
                      global(rotationKey(at, 'minutes'), v);
                      if (rule.trigger !== 'interval') global(rotationKey(at, 'trigger'), 'interval');
                    }
                  }} />
              </label>
              <label className="rotfield">
                <span className="t-cap">{tr('library.rotation.order')}</span>
                <Select size="sm" label={tr('library.rotation.order')} value={rule.order} onChange={v => global(rotationKey(at, 'order'), v)}
                  options={[{ value: 'sequential', label: tr('library.rotation.order.sequential') }, { value: 'shuffle', label: tr('library.rotation.order.shuffle') }]} />
              </label>
            </div>
          ) : (
            <div className="rotnext">
              {going && (upcoming.length > 0 || r.change.at > 0 || (activeMoves && activeRule.order === 'shuffle')) && (
                <>
                  <span className="t-cap3 lbl" id="rotdock-next">{tr('library.rotation.upcoming')}</span>
                  <ol aria-labelledby="rotdock-next">
                    {upcoming.map(t => (
                      <li key={t.id}>
                        <span className="mini" style={shapeVars(t.id)}><img src={thumbUrl(t.id, t.revision, 96, s.tick)} alt="" draggable={false} /></span>
                        <span className="ellipsis">{t.name}</span>
                      </li>
                    ))}
                    {/* Shuffled, each new round is drawn as it begins. */}
                    {activeMoves && activeRule.order === 'shuffle' && (
                      <li className="more t-cap3">{upcoming.length ? tr('library.rotation.then_random') : tr('library.rotation.order.shuffle')}</li>
                    )}
                    {/* Then the next period, with the theme it brings when that is known. */}
                    {r.change.at > 0 && (
                      <li className="change">
                        <span className="t-cap3 when">{whenText(r.change.at, now)}</span>
                        {brings ? (
                          <>
                            <span className="mini" style={shapeVars(brings.id)}><img src={thumbUrl(brings.id, brings.revision, 96, s.tick)} alt="" draggable={false} /></span>
                            <span className="ellipsis">{brings.name}</span>
                          </>
                        ) : <span className="t-cap3 more">{tr('library.rotation.order.shuffle')}</span>}
                      </li>
                    )}
                  </ol>
                </>
              )}
            </div>
          )}
          <IconButton size="sm" className="dockfold" label={tr(open ? 'library.rotation.collapse' : 'library.rotation.expand')}
            aria-expanded={open} aria-controls={open ? 'rotdock-list' : undefined}
            icon={open ? <ChevronDown16Regular /> : <ChevronUp16Regular />} onClick={toggle} />
        </div>
      </div>
    </section>
  );
}

// Copy, Rename and Delete carry the shield of an administrator's action; `hasIcons` keeps that
// column on every item, so all the names start at the same place. `extra` comes last.
export function ThemeMenuItems({ theme, onPage, extra }: { theme: ThemeEntry; onPage?: boolean; extra?: ReactNode }) {
  // One export or import at a time: not offered while the busy bar is up.
  const { busy } = useStore();
  return (
    <MenuList hasIcons>
      {!onPage && <MenuItem onClick={() => openTheme(theme.id)}>{tr('theme.customize')}</MenuItem>}
      {!onPage && <MenuItem onClick={() => setState({ lock: { theme: theme.id } })}>{tr('theme.lock_preview')}</MenuItem>}
      {!onPage && (inRotation(theme.id)
        ? <MenuItem onClick={() => removeFromRotation(theme.id)}>{tr('theme.rotation_remove')}</MenuItem>
        : <MenuItem onClick={() => addToRotation([theme.id])}>{tr('theme.rotation_add')}</MenuItem>)}
      {!onPage && <MenuDivider />}
      <MenuItem icon={<UacShield />} onClick={() => copyFlow(theme.id)}>{tr('theme.copy')}</MenuItem>
      {!theme.builtIn && <MenuItem icon={<UacShield />} onClick={() => renameFlow(theme.id)}>{tr('theme.rename')}</MenuItem>}
      <MenuItem disabled={!!busy} onClick={() => send('export', { theme: theme.id })}>{tr('theme.export')}</MenuItem>
      {theme.modifications > 0 && <MenuItem onClick={() => resetFlow(theme.id)}>{tr('theme.reset')}</MenuItem>}
      {!theme.builtIn && <MenuDivider />}
      {!theme.builtIn && <MenuItem icon={<UacShield />} onClick={() => deleteFlow(theme.id)}>{tr('theme.delete')}</MenuItem>}
      {extra}
    </MenuList>
  );
}

// A theme: its picture and name are one button that puts it in use; Customize and its menu sit over
// the picture's corner, beside that button rather than inside it.
function ThemeCard({ theme: t }: { theme: ThemeEntry }) {
  const [hover, setHover] = useState(false);
  const [menuOpen, setMenuOpen] = useState(false);
  const used = usedOn(t.id);
  // What it is, in a few words; that it is in use shows in its outline.
  const facts = [kindName(t.wallpaperKind), t.summary, t.author && !t.builtIn ? t.author : null].filter(Boolean).join(' · ');
  return (
    <article className={cx('tcard', used.length > 0 && 'use')} data-theme={t.id} style={shapeVars(t.id)}
      onPointerEnter={() => setHover(true)} onPointerLeave={() => setHover(false)}>
      <button type="button" className="hit" aria-pressed={used.length > 0}
        onClick={() => {
          // The theme in use is already applied; with a theme for each display, choosing it
          // again still asks which display to put it on.
          if (used.length && !perMonitor()) return;
          applyFlow(t.id);
        }}>
        <div className="thumb">
          <ThemePicture t={t} width={480} playing={hover} />
        </div>
        <div className="meta">
          <div className="nm ellipsis">{t.name}</div>
          <div className="t-cap3 ellipsis">{facts}</div>
        </div>
      </button>
      <div className="over">
        <div className={cx('hov', menuOpen && 'shown')}>
          <Button size="sm" onClick={() => openTheme(t.id)}>{tr('theme.customize')}</Button>
          <Menu open={menuOpen} onOpenChange={(_, d) => setMenuOpen(d.open)} positioning={{ position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" variant="secondary" label={tr('theme.more_named', { name: t.name })} tip={tr('common.more')} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu">
              <ThemeMenuItems theme={t} />
            </MenuPopover>
          </Menu>
        </div>
      </div>
    </article>
  );
}
