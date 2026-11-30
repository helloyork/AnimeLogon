// The Feed page: what the components on the logon screen keep for the person, which they fill in
// here (common/include/animelogon/alc.h FeedModule, app/src/host_feed.cpp). One card for each
// component of the themes shown now, in columns as tall as their cards; below them the other
// components that have data. Each card holds the modules the component declares, as controls. What is
// written goes to the AnimeLogon service, which checks it as the page does and keeps one copy for the
// whole computer: every person signed in to it sees and changes the same.
import { useEffect, useRef, useState, type KeyboardEvent, type PointerEvent as ReactPointerEvent, type ReactNode } from 'react';
import { Add16Regular, Delete16Regular, LockClosed16Regular, ReOrderDotsVertical16Regular, Warning16Regular } from '@fluentui/react-icons';
import { list, t, type Key } from '../i18n';
import { calm } from '../motion';
import { send } from '../native';
import { displayName, setState, switchOn, themeOf, useStore, writeFeed } from '../store';
import type { FeedCard, FeedModule, FeedValue, Monitor } from '../types';
import { Button, cx, IconButton, Select, Switch } from '../ui/controls';

type Fields = { [key: string]: FeedValue };
const isFields = (v: FeedValue | undefined): v is Fields => !!v && typeof v === 'object' && !Array.isArray(v);

/* --- the rules, as the service keeps them (alc.cpp IsModuleValue) --- */

const CONTROL = /[\u0000-\u001f\u007f]/;
const CONTROL_BUT_LINES = /[\u0000-\u0008\u000b-\u001f\u007f]/;
const DATE = /^\d{4}-\d{2}-\d{2}$/;
const TIME = /^([01]\d|2[0-3]):[0-5]\d$/;

function matches(pattern: string, text: string) {
  try {
    return new RegExp(`^(?:${pattern})$`, 'u').test(text);
  } catch {
    return true;  // the service has the last word
  }
}

// Why `v` will not do for `m`, or null when it will. `v` is what the field holds: words as typed.
function textProblem(m: FeedModule, v: string): string | null {
  if (!v) return m.required ? t('feed.invalid.required') : null;
  if (v.length > (m.length ?? 1000)) return t('feed.invalid.length', { n: m.length ?? 1000 });
  if ((m.multiline ? CONTROL_BUT_LINES : CONTROL).test(v)) return t('feed.invalid.chars');
  if (m.pattern && !matches(m.pattern, v)) return t('feed.invalid.pattern');
  return null;
}
function numberProblem(m: FeedModule, n: number): string | null {
  if (!Number.isFinite(n)) return t('feed.invalid.number');
  if (n < (m.min ?? -1e15) || n > (m.max ?? 1e15)) return t('feed.invalid.range');
  if (m.step && m.step > 0) {
    const steps = (n - (m.hasMin ? m.min ?? 0 : 0)) / m.step;
    if (Math.abs(steps - Math.round(steps)) > 1e-9 * Math.max(1, Math.abs(steps))) return t('feed.invalid.step');
  }
  return null;
}
function whenProblem(m: FeedModule, v: string): string | null {
  if (!(m.kind === 'date' ? DATE.test(v) && !Number.isNaN(Date.parse(v + 'T00:00:00Z')) : TIME.test(v))) return t('feed.invalid.format');
  if ((m.from && v < m.from) || (m.to && v > m.to)) return t('feed.invalid.range');
  return null;
}
// A list's item: what its fields say, or null.
function itemProblem(list: FeedModule, item: Fields): string | null {
  for (const f of list.fields ?? []) {
    const v = item[f.id];
    if (v === undefined || v === '') {
      if (f.required) return t('feed.invalid.required');
      continue;
    }
    const p = f.kind === 'text' ? textProblem(f, String(v)) : f.kind === 'number' ? numberProblem(f, Number(v))
      : f.kind === 'date' || f.kind === 'time' ? whenProblem(f, String(v)) : null;
    if (p) return p;
  }
  return null;
}

// How a number is written back into its field: as typed, without a float's tail.
const numberText = (n: number) => String(Math.round(n * 1e9) / 1e9);

/* --- the page --- */

export function FeedPage() {
  const s = useStore();
  const feed = s.feed;
  // Read again each time the page is shown, and when the window comes back to the front: another
  // person may have changed it, or the component's backend on the lock screen.
  useEffect(() => {
    send('feed');
    const again = () => send('feed');
    window.addEventListener('focus', again);
    return () => window.removeEventListener('focus', again);
  }, []);
  // Asked for from a theme's page: that component's card comes into view, marked for a moment.
  const focus = s.feedFocus;
  useEffect(() => {
    if (!focus || !feed) return;
    const card = document.querySelector<HTMLElement>(`[data-component="${focus.component}"]`);
    if (card) {
      card.scrollIntoView({ block: 'nearest', behavior: calm() ? 'auto' : 'smooth' });
      card.classList.add('pointed');
      setTimeout(() => card.classList.remove('pointed'), 1600);
    }
    setState({ feedFocus: null });
  }, [focus, feed]);

  const current = feed?.cards.filter(c => c.current) ?? [];
  const others = feed?.cards.filter(c => !c.current) ?? [];
  const locked = s.env.feedLocked;
  return (
    <main className="scroll">
      <div className="page feed">
        <div className="pagehead">
          <div className="titles">
            <h1 className="t-title">{t('feed.title')}</h1>
            <p className="t-cap">{t('feed.shared')}</p>
          </div>
          <div className="actions">
            {locked && <span className="t-cap lockstate"><LockClosed16Regular />{t('feed.locked')}</span>}
            <Button shield onClick={() => send('feedLock', { on: !locked })}>{t(locked ? 'feed.unlock' : 'feed.lock')}</Button>
          </div>
        </div>
        {feed && !feed.available && (
          <div className="notice" role="status">
            <Warning16Regular />
            <span>{t(s.env.on ? 'feed.unavailable' : 'feed.off')}</span>
            {!s.env.on && s.env.installed && <Button size="sm" shield onClick={switchOn}>{t('library.turn_on')}</Button>}
          </div>
        )}
        {feed && (
          <>
            {current.length ? (
              <div className="feed-grid">{current.map(c => <Card key={c.component} card={c} monitors={s.env.monitors} />)}</div>
            ) : (
              <p className="feed-empty t-cap">{t('feed.empty')}</p>
            )}
            {others.length > 0 && (
              <>
                <div className="sechead">
                  <h2 className="t-h">{t('feed.other')}</h2>
                  <span className="t-cap">{t('feed.other.detail')}</span>
                </div>
                <div className="feed-grid">{others.map(c => <Card key={c.component} card={c} monitors={s.env.monitors} />)}</div>
              </>
            )}
          </>
        )}
      </div>
    </main>
  );
}

// Where a component is used: its themes, each with its display in per-monitor mode.
function usedIn(card: FeedCard, monitors: Monitor[]) {
  const names = card.uses.map(u => {
    const name = themeOf(u.theme)?.name ?? u.theme;
    const m = u.monitor ? monitors.find(x => x.key === u.monitor) : undefined;
    return m ? t('feed.theme_on', { theme: name, display: displayName(m) }) : name;
  });
  return names.length ? t('feed.used_in', { themes: list(names) }) : '';
}

function Card({ card, monitors }: { card: FeedCard; monitors: Monitor[] }) {
  const write = (key: string, value: FeedValue | null) => writeFeed(card.component, key, value);
  const values = card.values ?? {};
  return (
    <article className="feed-card" data-component={card.component} aria-label={card.name}>
      <header className="fhead">
        <h2 className="t-h ellipsis">{card.name}</h2>
        {card.current && <p className="t-cap">{usedIn(card, monitors)}</p>}
      </header>
      {card.values === null && <p className="fmod t-cap">{t('feed.unreadable')}</p>}
      {card.modules.map((m, i) => (
        <Module key={m.id || `note-${i}`} module={m} value={m.id ? values[m.id] : undefined} write={v => write(m.id, v)} disabled={card.values === null} />
      ))}
    </article>
  );
}

function Labelled({ module: m, children, wide }: { module: FeedModule; children: ReactNode; wide?: boolean }) {
  return (
    <div className={cx('fmod', wide && 'wide')}>
      <div className="flabel">
        <span>{m.label}</span>
        {m.readonly && m.kind !== 'status' && <span className="t-cap3">{t('feed.readonly')}</span>}
      </div>
      {m.detail && <p className="t-cap fdetail">{m.detail}</p>}
      {children}
    </div>
  );
}

function Problem({ text }: { text: string | null }) {
  return text ? <p className="fproblem t-cap" role="alert">{text}</p> : null;
}

function Module({ module: m, value, write, disabled }: { module: FeedModule; value: FeedValue | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  if (m.kind === 'note') return <Note module={m} />;
  if (m.kind === 'status' || (m.readonly && m.kind !== 'list'))
    return <Labelled module={m}><p className="fvalue selectable">{shown(m, value) || t('feed.none')}</p></Labelled>;
  if (m.kind === 'list') return <Labelled module={m} wide><ListModule module={m} value={value} write={write} disabled={disabled} /></Labelled>;
  // A switch sits at the end of its label's row, as the settings' switches do.
  if (m.kind === 'toggle')
    return (
      <div className="fmod frow">
        <div className="lbl">
          <div className="flabel"><span>{m.label}</span></div>
          {m.detail && <p className="t-cap fdetail">{m.detail}</p>}
        </div>
        <Switch label={m.label} checked={value === true} disabled={disabled} onChange={on => write(on)} />
      </div>
    );
  return <Labelled module={m}><Field module={m} value={value} write={write} disabled={disabled} /></Labelled>;
}

// A value as words, for what the page only shows.
function shown(m: FeedModule, v: FeedValue | undefined): string {
  if (v === undefined) return '';
  if (m.kind === 'toggle') return t(v ? 'feed.yes' : 'feed.no');
  if (m.kind === 'choice') return m.options?.find(o => o.value === v)?.label ?? String(v);
  if (m.kind === 'place' && isFields(v)) return typeof v.name === 'string' && v.name ? v.name : `${v.lat}, ${v.lon}`;
  return typeof v === 'object' ? '' : String(v);
}

// A note's words, with each web address in them a link that opens in the person's browser.
function Note({ module: m }: { module: FeedModule }) {
  const parts = (m.text ?? '').split(/(https?:\/\/[^\s<>"'`{}|\\^]+[^\s<>"'`{}|\\^.,;:!?)\]，。；：！？）])/u);
  return (
    <div className="fmod fnote">
      {m.label && <div className="flabel"><span>{m.label}</span></div>}
      <p className="t-cap selectable">
        {parts.map((p, i) => (i % 2 ? <button key={i} type="button" className="link" onClick={() => send('feedLink', { url: p })}>{p}</button> : p))}
      </p>
    </div>
  );
}

/* --- one value --- */

function Field({ module: m, value, write, disabled }: { module: FeedModule; value: FeedValue | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  switch (m.kind) {
    case 'text': return <TextModule module={m} value={typeof value === 'string' ? value : ''} write={write} disabled={disabled} />;
    case 'number': return <NumberModule module={m} value={typeof value === 'number' ? value : undefined} write={write} disabled={disabled} />;
    case 'choice': {
      const options = [...(m.required ? [] : [{ value: '', label: t('feed.choice.none') }]), ...(m.options ?? [])];
      return <Select label={m.label} options={options} value={typeof value === 'string' ? value : ''} disabled={disabled} onChange={v => write(v ? v : null)} />;
    }
    case 'date':
    case 'time': return <WhenModule module={m} value={typeof value === 'string' ? value : ''} write={write} disabled={disabled} />;
    case 'place': return <PlaceModule module={m} value={isFields(value) ? value : undefined} write={write} disabled={disabled} />;
    default: return null;
  }
}

function TextModule({ module: m, value, write, disabled }: { module: FeedModule; value: string; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const [text, setText] = useState(value);
  const [problem, setProblem] = useState<string | null>(null);
  useEffect(() => { setText(value); setProblem(null); }, [value]);
  const commit = () => {
    if (text === value) return setProblem(null);
    const p = textProblem(m, text);
    setProblem(p);
    if (!p) write(text ? text : null);
  };
  const props = {
    'aria-label': m.label, value: text, disabled, spellCheck: false, maxLength: m.length,
    onChange: (e: { currentTarget: { value: string } }) => { setText(e.currentTarget.value); setProblem(null); },
    onBlur: commit,
  };
  return (
    <>
      <label className={cx('field', m.multiline && 'area', problem && 'bad')}>
        {m.multiline ? <textarea rows={3} {...props} />
          : <input type="text" {...props} onKeyDown={e => { if (e.key === 'Enter') commit(); else if (e.key === 'Escape') { setText(value); setProblem(null); } }} />}
      </label>
      <Problem text={problem} />
    </>
  );
}

function NumberModule({ module: m, value, write, disabled }: { module: FeedModule; value: number | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const written = value === undefined ? '' : numberText(value);
  const [text, setText] = useState(written);
  const [problem, setProblem] = useState<string | null>(null);
  useEffect(() => { setText(written); setProblem(null); }, [written]);
  const commit = () => {
    if (text.trim() === written) return setProblem(null);
    if (!text.trim()) {
      setProblem(m.required ? t('feed.invalid.required') : null);
      if (!m.required) write(null);
      return;
    }
    const n = Number(text.trim().replace('−', '-'));
    const p = numberProblem(m, n);
    setProblem(p);
    if (!p) write(n);
  };
  return (
    <>
      <label className={cx('field', 'num', 'narrowfield', problem && 'bad')}>
        <input aria-label={m.label} inputMode="decimal" value={text} disabled={disabled}
          onChange={e => { setText(e.currentTarget.value); setProblem(null); }} onBlur={commit}
          onKeyDown={e => { if (e.key === 'Enter') commit(); }} />
      </label>
      <Problem text={problem} />
    </>
  );
}

function WhenModule({ module: m, value, write, disabled }: { module: FeedModule; value: string; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const [text, setText] = useState(value);
  const [problem, setProblem] = useState<string | null>(null);
  useEffect(() => { setText(value); setProblem(null); }, [value]);
  const commit = (next = text) => {
    if (next === value) return setProblem(null);
    if (!next) {
      setProblem(m.required ? t('feed.invalid.required') : null);
      if (!m.required) write(null);
      return;
    }
    const p = whenProblem(m, next);
    setProblem(p);
    if (!p) write(next);
  };
  return (
    <>
      <label className={cx('field', 'narrowfield', problem && 'bad')}>
        <input type={m.kind} aria-label={m.label} value={text} disabled={disabled}
          min={m.from || (m.kind === 'date' ? '1601-01-01' : undefined)} max={m.to || (m.kind === 'date' ? '9999-12-31' : undefined)}
          onChange={e => { setText(e.currentTarget.value); setProblem(null); }} onBlur={() => commit()} />
      </label>
      <Problem text={problem} />
    </>
  );
}

function PlaceModule({ module: m, value, write, disabled }: { module: FeedModule; value: Fields | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const shownOf = (v: Fields | undefined) => ({
    name: typeof v?.name === 'string' ? v.name : '',
    lat: typeof v?.lat === 'number' ? numberText(v.lat) : '',
    lon: typeof v?.lon === 'number' ? numberText(v.lon) : '',
  });
  const [draft, setDraft] = useState(shownOf(value));
  const [problem, setProblem] = useState<string | null>(null);
  const key = JSON.stringify(value ?? null);
  useEffect(() => { setDraft(shownOf(value)); setProblem(null); }, [key]);
  const commit = () => {
    const was = shownOf(value);
    if (draft.name === was.name && draft.lat === was.lat && draft.lon === was.lon) return;
    if (!draft.name && !draft.lat && !draft.lon) {
      setProblem(m.required ? t('feed.invalid.required') : null);
      if (!m.required) write(null);
      return;
    }
    const lat = Number(draft.lat), lon = Number(draft.lon);
    if (!draft.lat || !draft.lon || !Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180 ||
        draft.name.length > 128 || CONTROL.test(draft.name))
      return setProblem(t('feed.invalid.place'));
    setProblem(null);
    write({ lat, lon, ...(draft.name ? { name: draft.name } : {}) });
  };
  const input = (field: 'name' | 'lat' | 'lon', label: Key) => (
    <label className={cx('field', field !== 'name' && 'num')}>
      <input aria-label={`${m.label} ${t(label)}`} placeholder={t(label)} value={draft[field]} disabled={disabled}
        inputMode={field === 'name' ? undefined : 'decimal'}
        onChange={e => { const v = e.currentTarget.value; setDraft(d => ({ ...d, [field]: v })); setProblem(null); }}
        onBlur={commit} onKeyDown={e => { if (e.key === 'Enter') commit(); }} />
    </label>
  );
  return (
    <>
      <div className="fplace">
        {input('name', 'feed.place.name')}
        {input('lat', 'feed.place.lat')}
        {input('lon', 'feed.place.lon')}
      </div>
      <Problem text={problem} />
    </>
  );
}

/* --- a list --- */

// A list of items: each item's switches as round check boxes before its words, its other fields after;
// added from the row at its foot, taken away with the button at its end, put in order by dragging
// the handle (or with the arrow keys on it). A list the component fills in is only shown.
function ListModule({ module: m, value, write, disabled }: { module: FeedModule; value: FeedValue | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const items: Fields[] = Array.isArray(value) ? value.filter(isFields) : [];
  const fields = m.fields ?? [];
  const main = fields.find(f => f.kind === 'text');
  const checks = fields.filter(f => f.kind === 'toggle');
  const rest = fields.filter(f => f !== main && f.kind !== 'toggle');
  const editable = !m.readonly && !disabled;
  const room = items.length < (m.items ?? 100);
  const [problem, setProblem] = useState<string | null>(null);
  // While an item is dragged: the order shown, and where each item was.
  const [order, setOrder] = useState<number[] | null>(null);
  const rows = useRef<(HTMLLIElement | null)[]>([]);
  const drag = useRef<{ from: number; pointer: number; mids: number[] } | null>(null);

  const commit = (next: Fields[]) => {
    for (const item of next) {
      const p = itemProblem(m, item);
      if (p) return setProblem(p);
    }
    if (m.required && !next.length) return setProblem(t('feed.invalid.required'));
    setProblem(null);
    write(next.length ? next : null);
  };
  const change = (i: number, field: string, v: FeedValue | null) => {
    const next = items.map((item, k) => {
      if (k !== i) return item;
      const copy = { ...item };
      if (v === null) delete copy[field];
      else copy[field] = v;
      return copy;
    });
    commit(next);
  };
  const move = (from: number, to: number) => {
    if (to < 0 || to >= items.length || from === to) return;
    const next = [...items];
    const [item] = next.splice(from, 1);
    next.splice(to, 0, item);
    commit(next);
  };
  // A new item: what was typed for its words, each field it must have at a value it takes.
  const add = (words: string) => {
    const item: Fields = {};
    for (const f of fields) {
      if (f === main) { if (words) item[f.id] = words; continue; }
      if (f.kind === 'toggle') item[f.id] = false;
      else if (!f.required) continue;
      else if (f.kind === 'choice' && f.options?.length) item[f.id] = f.options[0].value;
      else if (f.kind === 'number') item[f.id] = f.hasMin ? f.min ?? 0 : Math.min(Math.max(0, f.min ?? 0), f.max ?? 0);
      else if (f.kind === 'date') item[f.id] = f.from || new Date().toISOString().slice(0, 10);
      else if (f.kind === 'time') item[f.id] = f.from || '09:00';
    }
    commit([...items, item]);
  };

  const startDrag = (e: ReactPointerEvent<HTMLButtonElement>, from: number) => {
    if (e.button !== 0) return;
    e.currentTarget.setPointerCapture(e.pointerId);
    const mids = rows.current.slice(0, items.length).map(r => (r ? r.getBoundingClientRect().top + r.offsetHeight / 2 : 0));
    drag.current = { from, pointer: e.pointerId, mids };
    setOrder(items.map((_, k) => k));
  };
  const dragTo = (e: ReactPointerEvent<HTMLButtonElement>) => {
    const d = drag.current;
    if (!d || e.pointerId !== d.pointer) return;
    const to = d.mids.filter((y, k) => k !== d.from && y < e.clientY).length;
    const next = items.map((_, k) => k).filter(k => k !== d.from);
    next.splice(to, 0, d.from);
    setOrder(next);
  };
  const endDrag = () => {
    const d = drag.current;
    drag.current = null;
    const shownOrder = order;
    setOrder(null);
    if (!d || !shownOrder) return;
    const to = shownOrder.indexOf(d.from);
    if (to !== d.from) move(d.from, to);
  };
  const handleKey = (e: KeyboardEvent<HTMLButtonElement>, i: number) => {
    if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
      e.preventDefault();
      move(i, i + (e.key === 'ArrowUp' ? -1 : 1));
    }
  };

  const shownRows = order ?? items.map((_, k) => k);
  return (
    <>
      {items.length ? (
        <ul className={cx('flist', order && 'dragging')}>
          {shownRows.map(k => {
            const item = items[k];
            const done = checks.length > 0 && item[checks[0].id] === true;
            return (
              <li key={k} ref={el => { rows.current[k] = el; }} className={cx('fitem', done && 'done', order && drag.current?.from === k && 'lifted')}>
                {editable && (
                  <button type="button" className="fhandle" aria-label={t('feed.move_item')} title={t('feed.move_item')}
                    onPointerDown={e => startDrag(e, k)} onPointerMove={dragTo} onPointerUp={endDrag} onPointerCancel={endDrag}
                    onKeyDown={e => handleKey(e, k)}>
                    <ReOrderDotsVertical16Regular />
                  </button>
                )}
                {checks.map(c => (
                  <input key={c.id} type="checkbox" className="fcheck" aria-label={c.label} title={c.label} checked={item[c.id] === true}
                    disabled={!editable} onChange={e => change(k, c.id, e.currentTarget.checked)} />
                ))}
                {main && <ItemText field={main} value={typeof item[main.id] === 'string' ? (item[main.id] as string) : ''} editable={editable}
                  write={v => change(k, main.id, v)} grow />}
                {rest.map(f => <ItemField key={f.id} field={f} value={item[f.id]} editable={editable} write={v => change(k, f.id, v)} />)}
                {editable && (
                  <IconButton size="sm" variant="ghost" className="fremove" label={t('feed.remove_item')} icon={<Delete16Regular />}
                    onClick={() => commit(items.filter((_, x) => x !== k))} />
                )}
              </li>
            );
          })}
        </ul>
      ) : (
        <p className="t-cap fempty">{t('feed.list.empty')}</p>
      )}
      {editable && (room ? <AddRow main={main} add={add} label={m.label} /> : <p className="t-cap3 ffull">{t('feed.full')}</p>)}
      {editable && items.length > 0 && <p className="t-cap3 fcount num">{t('feed.count', { n: items.length, max: m.items ?? 100 })}</p>}
      <Problem text={problem} />
    </>
  );
}

function AddRow({ main, add, label }: { main: FeedModule | undefined; add: (words: string) => void; label: string }) {
  const [text, setText] = useState('');
  if (!main)
    return <Button size="sm" variant="ghost" icon={<Add16Regular />} className="fadd-button" onClick={() => add('')}>{t('feed.add')}</Button>;
  const commit = () => {
    const words = text.trim();
    if (!words) return;
    add(words);
    setText('');
  };
  return (
    <div className="fadd">
      <Add16Regular />
      <input aria-label={`${label} ${t('feed.add')}`} placeholder={t('feed.add')} value={text} maxLength={main.length} spellCheck={false}
        onChange={e => setText(e.currentTarget.value)} onKeyDown={e => { if (e.key === 'Enter') commit(); }} />
    </div>
  );
}

// An item's words, written when the field is left or Enter pressed.
function ItemText({ field, value, editable, write, grow }: { field: FeedModule; value: string; editable: boolean; write: (v: FeedValue | null) => void; grow?: boolean }) {
  const [text, setText] = useState(value);
  useEffect(() => setText(value), [value]);
  if (!editable) return <span className={cx('itext', grow && 'grow')}>{value}</span>;
  const commit = () => {
    if (text === value) return;
    if (textProblem(field, text)) return setText(value);
    write(text ? text : null);
  };
  return (
    <input className={cx('itext', grow && 'grow')} aria-label={field.label} value={text} maxLength={field.length} spellCheck={false}
      onChange={e => setText(e.currentTarget.value)} onBlur={commit}
      onKeyDown={e => { if (e.key === 'Enter') e.currentTarget.blur(); else if (e.key === 'Escape') setText(value); }} />
  );
}

// An item's other fields, small, after its words.
function ItemField({ field: f, value, editable, write }: { field: FeedModule; value: FeedValue | undefined; editable: boolean; write: (v: FeedValue | null) => void }) {
  if (f.kind === 'text') return <ItemText field={f} value={typeof value === 'string' ? value : ''} editable={editable} write={write} />;
  if (!editable) return <span className="ival t-cap">{shown(f, value)}</span>;
  if (f.kind === 'choice') {
    const options = [...(f.required ? [] : [{ value: '', label: t('feed.choice.none') }]), ...(f.options ?? [])];
    return <Select size="sm" className="ichoice" label={f.label} options={options} value={typeof value === 'string' ? value : ''} onChange={v => write(v ? v : null)} />;
  }
  if (f.kind === 'date' || f.kind === 'time')
    return (
      <input type={f.kind} className="ival" aria-label={f.label} title={f.label} value={typeof value === 'string' ? value : ''}
        min={f.from || undefined} max={f.to || undefined}
        onChange={e => { const v = e.currentTarget.value; if (!v) { if (!f.required) write(null); } else if (!whenProblem(f, v)) write(v); }} />
    );
  if (f.kind === 'number')
    return <ItemNumber field={f} value={typeof value === 'number' ? value : undefined} write={write} />;
  if (f.kind === 'place') return <span className="ival t-cap">{shown(f, value)}</span>;
  return null;
}

function ItemNumber({ field: f, value, write }: { field: FeedModule; value: number | undefined; write: (v: FeedValue | null) => void }) {
  const written = value === undefined ? '' : numberText(value);
  const [text, setText] = useState(written);
  useEffect(() => setText(written), [written]);
  const commit = () => {
    if (text.trim() === written) return;
    if (!text.trim()) return f.required ? setText(written) : write(null);
    const n = Number(text.trim());
    if (numberProblem(f, n)) return setText(written);
    write(n);
  };
  return (
    <input className="ival inum" aria-label={f.label} title={f.label} inputMode="decimal" value={text}
      onChange={e => setText(e.currentTarget.value)} onBlur={commit} onKeyDown={e => { if (e.key === 'Enter') e.currentTarget.blur(); }} />
  );
}
