// The Feed page: what the components on the logon screen keep for the person, which they fill in
// here (common/include/animelogon/alc.h FeedModule, app/src/host_feed.cpp). The library's themes are
// listed down the left, each with its picture, in a column that scrolls on its own; beside it is a
// card for each component of the theme chosen there that keeps data, in columns as tall as their
// cards. The list's last entry holds the other components that have data. The first time the page
// is entered after the app starts, the theme chosen in the library is chosen; after that the page
// keeps what was chosen. Each card holds the modules the component declares, as controls. What is
// written goes to the AnimeLogon service, which checks it as the page does and keeps one copy for
// the whole computer: every person signed in to it sees and changes the same, in every theme that
// shows the component.
//
// The page itself says little: what a component's author explains (a note, a module's detail) is
// behind an information icon beside the name it belongs to, and only a note with a web address in it,
// where the person is to go for a token say, is written out.
//
// A field writes what is typed into it when it is left or Enter is pressed, a moment after typing
// stops, and when the page goes away, the window is hidden or it closes (drafts.ts). Words typed into
// a list's foot become an item the same way, and typing goes on in that item.
import { useEffect, useLayoutEffect, useRef, useState, type KeyboardEvent, type PointerEvent as ReactPointerEvent, type ReactNode, type RefObject } from 'react';
import { flushSync } from 'react-dom';
import { Add16Regular, CalendarLtr16Regular, Clock16Regular, Delete16Regular, LockClosed16Regular, PuzzlePiece20Regular, ReOrderDotsVertical16Regular, Warning16Regular } from '@fluentui/react-icons';
import { currentLang, list, t, tn, type Key } from '../i18n';
import { calm } from '../motion';
import { send, thumbUrl } from '../native';
import { FEED_OTHER, favoritesFirst, getState, libraryTheme, setState, switchOn, themeOf, usedOn, useStore, writeFeed } from '../store';
import type { FeedCard, FeedModule, FeedValue, ThemeEntry } from '../types';
import { Button, cx, IconButton, InfoTip, Select, Switch } from '../ui/controls';
import { PlaceCredit, placeNear, PlaceSearch, usePlaceNear, whereOf, type FoundPlace } from '../ui/places';
import { Draft, flushDrafts } from './drafts';
import { newItem, type Fields } from './items';

const isFields = (v: FeedValue | undefined): v is Fields => !!v && typeof v === 'object' && !Array.isArray(v);

// A field's Draft (drafts.ts). `dirty` says whether what the field holds differs from what is
// written, and `typed` is what it holds, so each change starts the pause again; `save` writes it
// quietly, without saying what is wrong with words it cannot take. What is waiting is written too when
// the field goes away: the page left, or the card or the item gone. `compose` goes on the field's
// input, for an input method's compositions.
function useDraft(dirty: boolean, typed: unknown, save: () => void) {
  const latest = useRef(save);
  useLayoutEffect(() => { latest.current = save; });
  const [draft] = useState(() => new Draft(() => latest.current()));
  useEffect(() => { draft.changed(dirty); }, [draft, dirty, typed]);
  useEffect(() => () => draft.now(), [draft]);
  const compose = { onCompositionStart: () => draft.compose(true), onCompositionEnd: () => draft.compose(false) };
  return { draft, compose };
}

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
    // The window minimised or hidden: what is typed is written now.
    const hidden = () => { if (document.hidden) flushDrafts(); };
    document.addEventListener('visibilitychange', hidden);
    return () => {
      window.removeEventListener('focus', again);
      document.removeEventListener('visibilitychange', hidden);
    };
  }, []);
  // The first time the page is entered after the app starts: the theme chosen in the library.
  useEffect(() => {
    if (getState().feedTheme === null) setState({ feedTheme: libraryTheme() });
  }, []);
  // The themes as the library orders them, its favourites first as they were when the page was entered.
  const [favorites] = useState(() => getState().lib?.settings.favorites ?? []);
  const themes = favoritesFirst(s.lib?.themes ?? [], favorites);

  const held = feed?.themes ?? {};
  const cards = new Map((feed?.cards ?? []).map(c => [c.component, c]));
  const inThemes = new Set(Object.values(held).flat());
  const others = (feed?.cards ?? []).filter(c => !inThemes.has(c.component));
  // What is chosen, while it is there: a theme deleted since, or the others once none is left, give
  // way to the library's theme.
  const chosen = s.feedTheme;
  const at = chosen === FEED_OTHER ? (others.length || !feed ? FEED_OTHER : libraryTheme())
    : chosen && themeOf(chosen) ? chosen : libraryTheme();
  const shown = at === FEED_OTHER ? others : (held[at] ?? []).map(id => cards.get(id)).filter((c): c is FeedCard => !!c);
  // The other themes that show a component: what is filled in here shows there too.
  const alsoIn = (component: string) =>
    at === FEED_OTHER ? [] : themes.filter(x => x.id !== at && held[x.id]?.includes(component)).map(x => x.name);

  // Asked for from a theme's page: that component's card comes into view, marked for a moment. When the
  // theme chosen does not hold it, the first that does is chosen, else the other components.
  const focus = s.feedFocus;
  useEffect(() => {
    if (!focus || !feed) return;
    if (!shown.some(c => c.component === focus.component)) {
      const holder = themes.find(x => held[x.id]?.includes(focus.component));
      const next = holder ? holder.id : others.some(c => c.component === focus.component) ? FEED_OTHER : null;
      setState(next && next !== at ? { feedTheme: next } : { feedFocus: null });
      return;
    }
    const card = document.querySelector<HTMLElement>(`[data-component="${focus.component}"]`);
    if (card) {
      card.scrollIntoView({ block: 'nearest', behavior: calm() ? 'auto' : 'smooth' });
      card.classList.add('pointed');
      setTimeout(() => card.classList.remove('pointed'), 1600);
    }
    setState({ feedFocus: null });
  }, [focus, feed, at]);

  const locked = s.env.feedLocked;
  const theme = at === FEED_OTHER ? null : themeOf(at);
  return (
    <main className="feedpage" aria-label={t('feed.title')}>
      <ThemeList themes={themes} at={at} held={feed ? held : null} others={others.length} pick={id => setState({ feedTheme: id })} />
      <div className="scroll">
        <div className="page feed">
          <div className="pagehead">
            <h1 className="t-title ellipsis">{theme ? theme.name : t('feed.other')}</h1>
            <div className="actions">
              {locked && <span className="t-cap lockstate"><LockClosed16Regular />{t('feed.locked')}</span>}
              <Button shield onClick={() => send('feedLock', { on: !locked })}>{t(locked ? 'feed.unlock' : 'feed.lock')}</Button>
              <InfoTip label={t('feed.page.about')} text={t('feed.page.info')} />
            </div>
          </div>
          {feed && !feed.available && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{t(s.env.on ? 'feed.unavailable' : 'feed.off')}</span>
              {!s.env.on && s.env.installed && <Button size="sm" shield onClick={switchOn}>{t('library.turn_on')}</Button>}
            </div>
          )}
          <section id="feed-panel" role="tabpanel" aria-labelledby={'feednav-' + at}>
            {feed && (shown.length ? (
              <div className="feed-grid">{shown.map(c => <Card key={c.component} card={c} alsoIn={alsoIn(c.component)} />)}</div>
            ) : (
              <p className="feed-empty t-cap">{t('feed.empty')}</p>
            ))}
          </section>
        </div>
      </div>
    </main>
  );
}

// The library's themes, a picture and a name each, and after them the other components that have
// data. One is chosen at a time, with a click or the arrow keys; the one chosen comes into view.
function ThemeList({ themes, at, held, others, pick }: {
  themes: ThemeEntry[];
  at: string;
  held: Record<string, string[]> | null;  // null until the native side has said
  others: number;
  pick: (id: string) => void;
}) {
  const s = useStore();
  const entries = [...themes.map(x => x.id), ...(others ? [FEED_OTHER] : [])];
  const rows = useRef(new Map<string, HTMLButtonElement>());
  useEffect(() => { rows.current.get(at)?.scrollIntoView({ block: 'nearest' }); }, [at]);
  const step = (e: KeyboardEvent<HTMLButtonElement>, id: string) => {
    const i = entries.indexOf(id);
    const to = e.key === 'ArrowDown' ? i + 1 : e.key === 'ArrowUp' ? i - 1 : e.key === 'Home' ? 0 : e.key === 'End' ? entries.length - 1 : null;
    if (to === null) return;
    e.preventDefault();
    const next = entries[Math.min(Math.max(to, 0), entries.length - 1)];
    pick(next);
    rows.current.get(next)?.focus();
  };
  const tab = (id: string, picture: ReactNode, name: string, facts: string, count: number, quiet: boolean) => (
    <button key={id} ref={el => { if (el) rows.current.set(id, el); else rows.current.delete(id); }} type="button" role="tab"
      id={'feednav-' + id} aria-selected={at === id} aria-controls="feed-panel" tabIndex={at === id ? 0 : -1}
      className={cx('fnav', quiet && 'quiet')} onClick={() => pick(id)} onKeyDown={e => step(e, id)}>
      {picture}
      <span className="words">
        <span className="nm ellipsis">{name}</span>
        {facts && <span className="sum ellipsis">{facts}</span>}
      </span>
      {count > 0 && <span className="n num" aria-label={tn('feed.nav.count', count)}>{count}</span>}
    </button>
  );
  return (
    <div className="feednav">
      <h2 className="feednav-head" id="feednav-head">{t('feed.nav')}</h2>
      <div role="tablist" aria-orientation="vertical" aria-labelledby="feednav-head">
        {themes.map(x => {
          const n = held?.[x.id]?.length ?? 0;
          return tab(x.id, <span className="pic"><img src={thumbUrl(x.id, x.revision, 224, s.tick)} alt="" draggable={false} /></span>, x.name, usedOn(x.id).join(' · '), n, !!held && !n);
        })}
        {others > 0 && tab(FEED_OTHER, <span className="pic other"><PuzzlePiece20Regular /></span>, t('feed.other'), '', others, false)}
      </div>
    </div>
  );
}

function Card({ card, alsoIn }: { card: FeedCard; alsoIn: string[] }) {
  const write = (key: string, value: FeedValue | null) => writeFeed(card.component, key, value);
  const values = card.values ?? {};
  // What the card's information icon says: the component's notes, and the other themes that show the same data.
  const about = [
    ...card.modules.filter(m => m.kind === 'note' && !m.label && !LINK.test(m.text ?? '')).map(m => m.text ?? ''),
    alsoIn.length ? t('feed.also_in', { themes: list(alsoIn) }) : '',
  ];
  return (
    <article className="feed-card" data-component={card.component} aria-label={card.name}>
      <header className="fhead">
        <h3 className="t-h ellipsis">{card.name}</h3>
        <About name={card.name} text={about} />
      </header>
      {card.values === null && <p className="fmod t-cap">{t('feed.unreadable')}</p>}
      {card.modules.map((m, i) => m.kind === 'secret' ? (
        <SecretModule key={m.id} module={m} filled={(card.secrets ?? []).includes(m.id)}
          write={v => send('feedSecret', { component: card.component, key: m.id, value: v })} disabled={card.values === null} />
      ) : (
        <Module key={m.id || `note-${i}`} module={m} card={card.name} value={m.id ? values[m.id] : undefined} write={v => write(m.id, v)} disabled={card.values === null} />
      ))}
    </article>
  );
}

// The information icon beside a name, with what there is to say of it; nothing where there is nothing.
function About({ name, text }: { name: string; text: (string | undefined)[] }) {
  const words = text.filter(Boolean).join('\n');
  return words ? <InfoTip label={t('feed.about', { name })} text={words} /> : null;
}

// `card`: the card's name, which a module of the same name (the to-do list's list) does not say again.
function Labelled({ module: m, card, children }: { module: FeedModule; card: string; children: ReactNode }) {
  return (
    <div className="fmod">
      {(m.label !== card || m.detail) && (
        <div className="flabel">
          <span>{m.label}</span>
          <About name={m.label} text={[m.detail]} />
        </div>
      )}
      {children}
    </div>
  );
}

function Problem({ text }: { text: string | null }) {
  return text ? <p className="fproblem t-cap" role="alert">{text}</p> : null;
}

function Module({ module: m, card, value, write, disabled }: { module: FeedModule; card: string; value: FeedValue | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  if (m.kind === 'note') return <Note module={m} />;
  if (m.kind === 'status' || (m.readonly && m.kind !== 'list'))
    return <Labelled module={m} card={card}><p className="fvalue selectable">{shown(m, value) || t('feed.none')}</p></Labelled>;
  if (m.kind === 'list') return <Labelled module={m} card={card}><ListModule module={m} value={value} write={write} disabled={disabled} /></Labelled>;
  // A switch sits at the end of its label's row, as the settings' switches do.
  if (m.kind === 'toggle')
    return (
      <div className="fmod frow">
        <div className="flabel">
          <span>{m.label}</span>
          <About name={m.label} text={[m.detail]} />
        </div>
        <Switch label={m.label} checked={value === true} disabled={disabled} onChange={on => write(on)} />
      </div>
    );
  return <Labelled module={m} card={card}><Field module={m} value={value} write={write} disabled={disabled} /></Labelled>;
}

// A value as words, for what the page only shows.
function shown(m: FeedModule, v: FeedValue | undefined): string {
  if (v === undefined) return '';
  if (m.kind === 'toggle') return t(v ? 'feed.yes' : 'feed.no');
  if (m.kind === 'choice') return m.options?.find(o => o.value === v)?.label ?? String(v);
  if (m.kind === 'place' && isFields(v)) return placeName(v) || `${v.lat}, ${v.lon}`;
  return typeof v === 'object' ? '' : String(v);
}

// A place's names by language, as the search gave them (alcplaces.h); empty for none.
const namesOf = (v: Fields | undefined): string[] =>
  v && isFields(v.names) ? Object.values(v.names).filter((n): n is string => typeof n === 'string' && !!n) : [];
// The name the person gave a place themselves, rather than one of its own names; empty for none.
const ownName = (v: Fields | undefined) => (typeof v?.name === 'string' && !namesOf(v).includes(v.name) ? v.name : '');
// A place's name as the page shows it: the person's own, else the place's in the interface language
// (the name kept is the place's in the language it was chosen in, and the lock screen shows it in its own).
function placeName(v: Fields | undefined): string {
  const names = v && isFields(v.names) ? v.names : undefined;
  const named = names?.[currentLang()] ?? names?.en;
  return ownName(v) || (typeof named === 'string' && named) || (typeof v?.name === 'string' ? v.name : '');
}

// A note with a web address in it: its words, each address a link that opens in the person's browser.
// One without is behind the information icon of its own label, or with none, of the card's name.
const LINK = /(https?:\/\/[^\s<>"'`{}|\\^]+[^\s<>"'`{}|\\^.,;:!?)\]，。；：！？）])/u;
function Note({ module: m }: { module: FeedModule }) {
  const parts = (m.text ?? '').split(LINK);
  if (parts.length < 2)
    return m.label ? <div className="fmod"><div className="flabel"><span>{m.label}</span><About name={m.label} text={[m.text]} /></div></div> : null;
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
    case 'host': return <HostModule module={m} value={typeof value === 'string' ? value : ''} write={write} disabled={disabled} />;
    default: return null;
  }
}

function TextModule({ module: m, value, write, disabled }: { module: FeedModule; value: string; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const [text, setText] = useState(value);
  const [problem, setProblem] = useState<string | null>(null);
  useEffect(() => { setText(value); setProblem(null); }, [value]);
  // `quiet`: written after a pause, saying nothing of words it cannot take.
  const commit = (quiet = false) => {
    if (!quiet) draft.forget();
    if (text === value) return setProblem(null);
    const p = textProblem(m, text);
    if (!quiet) setProblem(p);
    if (!p) write(text ? text : null);
  };
  const { draft, compose } = useDraft(!disabled && text !== value, text, () => commit(true));
  const props = {
    'aria-label': m.label, value: text, disabled, spellCheck: false, maxLength: m.length, ...compose,
    onChange: (e: { currentTarget: { value: string } }) => { setText(e.currentTarget.value); setProblem(null); },
    onBlur: () => commit(),
  };
  return (
    <>
      <label className={cx('field', m.multiline && 'multiline', problem && 'bad')}>
        {m.multiline ? <textarea rows={3} {...props} />
          : <input type="text" {...props} onKeyDown={e => { if (e.key === 'Enter') commit(); else if (e.key === 'Escape') { draft.forget(); setText(value); setProblem(null); } }} />}
      </label>
      <Problem text={problem} />
    </>
  );
}

// A token or private link: written here, never shown back. The page only knows whether it is filled
// in; the value goes to the AnimeLogon service, which gives it to the component's backend alone.
function SecretModule({ module: m, filled, write, disabled }: {
  module: FeedModule; filled: boolean; write: (v: string | null) => void; disabled: boolean;
}) {
  const [text, setText] = useState('');
  const [problem, setProblem] = useState<string | null>(null);
  const save = () => {
    if (!text) return setProblem(null);
    const p = text.length > (m.length ?? 4096) ? t('feed.invalid.length', { n: m.length ?? 4096 })
      : CONTROL.test(text) ? t('feed.invalid.chars') : m.pattern && !matches(m.pattern, text) ? t('feed.invalid.pattern') : null;
    setProblem(p);
    if (p) return;
    write(text);
    setText('');
  };
  return (
    <div className="fmod">
      <div className="flabel">
        <span>{m.label}</span>
        <About name={m.label} text={[m.detail, t('feed.secret.kept')]} />
        {filled && <span className="t-cap3">{t('feed.secret.set')}</span>}
      </div>
      <div className="fsecret">
        <label className={cx('field', problem && 'bad')}>
          <input type="password" aria-label={m.label} value={text} disabled={disabled} spellCheck={false} autoComplete="off"
            placeholder={t(filled ? 'feed.secret.replace' : 'feed.secret.enter')} maxLength={m.length}
            onChange={e => { setText(e.currentTarget.value); setProblem(null); }}
            onKeyDown={e => { if (e.key === 'Enter') save(); else if (e.key === 'Escape') { setText(''); setProblem(null); } }} />
        </label>
        <Button size="sm" disabled={disabled || !text} onClick={save}>{t('feed.secret.save')}</Button>
        {filled && <Button size="sm" disabled={disabled} onClick={() => write(null)}>{t('feed.secret.clear')}</Button>}
      </div>
      <Problem text={problem} />
    </div>
  );
}

// The address of the person's own service, scheme://host[:port], as the service checks it
// (netallow.cpp ParseOrigin); the service has the last word on the host.
const ORIGIN = /^(https?):\/\/(\[[0-9a-fA-F:.]+\]|[^\s/?#:@*\\]+)(:\d{1,5})?\/?$/u;
function HostModule({ module: m, value, write, disabled }: { module: FeedModule; value: string; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const [text, setText] = useState(value);
  const [problem, setProblem] = useState<string | null>(null);
  useEffect(() => { setText(value); setProblem(null); }, [value]);
  const schemes = m.schemes ?? ['http', 'https'];
  // `quiet`: written after a pause, saying nothing of an address it cannot take, and only as typed,
  // so that the field does not change under the caret.
  const commit = (quiet = false) => {
    if (!quiet) draft.forget();
    const v = text.trim();
    if (v === value) return setProblem(null);
    if (quiet && v !== text) return;
    if (!v) {
      if (m.required) return quiet ? undefined : setProblem(t('feed.invalid.required'));
      setProblem(null);
      return write(null);
    }
    const found = ORIGIN.exec(v);
    const port = found?.[3] ? Number(found[3].slice(1)) : 1;
    const p = !found || port < 1 || port > 65535 ? t('feed.invalid.address')
      : !schemes.includes(found[1].toLowerCase()) ? t('feed.invalid.scheme', { schemes: list(schemes.map(x => x + '://')) }) : null;
    if (!quiet) setProblem(p);
    if (!p) write(v);
  };
  const { draft, compose } = useDraft(!disabled && text.trim() !== value, text, () => commit(true));
  return (
    <>
      <label className={cx('field', problem && 'bad')}>
        <input type="text" aria-label={m.label} value={text} disabled={disabled} spellCheck={false} placeholder="http://192.168.1.10:8123" {...compose}
          onChange={e => { setText(e.currentTarget.value); setProblem(null); }} onBlur={() => commit()}
          onKeyDown={e => { if (e.key === 'Enter') commit(); else if (e.key === 'Escape') { draft.forget(); setText(value); setProblem(null); } }} />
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
  // `quiet`: written after a pause, saying nothing of what it cannot take, and only a number written
  // as it would be shown, so that "1." or "1.50" being typed is not turned into 1 or 1.5 under the caret.
  const commit = (quiet = false) => {
    if (!quiet) draft.forget();
    if (text.trim() === written) return setProblem(null);
    if (!text.trim()) {
      if (!quiet || !m.required) setProblem(m.required ? t('feed.invalid.required') : null);
      if (!m.required) write(null);
      return;
    }
    const n = Number(text.trim().replace('−', '-'));
    const p = numberProblem(m, n);
    if (quiet && (p || numberText(n) !== text)) return;
    setProblem(p);
    if (!p) write(n);
  };
  const { draft, compose } = useDraft(!disabled && text.trim() !== written, text, () => commit(true));
  return (
    <>
      <label className={cx('field', 'num', 'narrowfield', problem && 'bad')}>
        <input aria-label={m.label} inputMode="decimal" value={text} disabled={disabled} {...compose}
          onChange={e => { setText(e.currentTarget.value); setProblem(null); }} onBlur={() => commit()}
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
  // `quiet`: written after a pause, saying nothing of what it cannot take.
  const commit = (quiet = false) => {
    if (!quiet) draft.forget();
    if (text === value) return setProblem(null);
    if (!text) {
      if (!quiet || !m.required) setProblem(m.required ? t('feed.invalid.required') : null);
      if (!m.required) write(null);
      return;
    }
    const p = whenProblem(m, text);
    if (!quiet) setProblem(p);
    if (!p) write(text);
  };
  const { draft } = useDraft(!disabled && text !== value, text, () => commit(true));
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

// A place: a city found by searching for it, or a latitude and a longitude typed (in the search box
// or the fields under it), kept with the place's time zone and names (alcplaces.h); and the name the
// component shows it by, which follows the lock screen's language unless the person writes their own.
function PlaceModule({ module: m, value, write, disabled }: { module: FeedModule; value: Fields | undefined; write: (v: FeedValue | null) => void; disabled: boolean }) {
  const { env } = useStore();
  const shownOf = (v: Fields | undefined) => ({
    name: placeName(v),
    lat: typeof v?.lat === 'number' ? numberText(v.lat) : '',
    lon: typeof v?.lon === 'number' ? numberText(v.lon) : '',
  });
  const [draft, setDraft] = useState(shownOf(value));
  const [problem, setProblem] = useState<string | null>(null);
  const key = JSON.stringify(value ?? null);
  useEffect(() => { setDraft(shownOf(value)); setProblem(null); }, [key, env.lang]);
  const point = typeof value?.lat === 'number' && typeof value?.lon === 'number' ? { lat: value.lat, lon: value.lon } : null;
  const here = usePlaceNear(point, env.lang);
  // The place at `lat`,`lon` with its time zone and names, named `name` where the person gave a name
  // of their own (one that is none of the place's names), else by its name in the interface language.
  const place = async (lat: number, lon: number, name: string, found?: FoundPlace | null) => {
    const near = found ?? (await placeNear(lat, lon));
    const own = name && !namesOf(value).includes(name) && !(near && Object.values(near.names).includes(name)) ? name : '';
    const named = own || near?.name || name;
    setProblem(null);
    write({ lat, lon, ...(named ? { name: named } : {}), ...(near ? { tz: near.tz, names: near.names } : {}) });
  };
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
    // A name the place had for the coordinates it had follows the place the new ones are at.
    const moved = draft.lat !== was.lat || draft.lon !== was.lon;
    place(lat, lon, moved && !ownName(value) && draft.name === was.name ? '' : draft.name);
  };
  const input = (field: 'name' | 'lat' | 'lon', label: Key) => (
    <label className={cx('field', field !== 'name' && 'num')}>
      <input aria-label={`${m.label} ${t(label)}`} placeholder={t(label)} value={draft[field]} disabled={disabled}
        inputMode={field === 'name' ? undefined : 'decimal'}
        onChange={e => { const v = e.currentTarget.value; setDraft(d => ({ ...d, [field]: v })); setProblem(null); }}
        onBlur={commit} onKeyDown={e => { if (e.key === 'Enter') commit(); }} />
    </label>
  );
  const tz = typeof value?.tz === 'string' ? value.tz : here?.tz;
  return (
    <>
      <PlaceSearch label={m.label} shown={here?.name ?? ''} size="md" disabled={disabled}
        onPick={p => place(p.lat, p.lon, ownName(value), p)} onCoordinates={(lat, lon) => place(lat, lon, ownName(value))} />
      <div className="fplace">
        {input('name', 'feed.place.name')}
        {input('lat', 'feed.place.lat')}
        {input('lon', 'feed.place.lon')}
      </div>
      <Problem text={problem} />
      {here && <p className="t-cap3 fwhere">{[here.name, whereOf(here), tz && t('place.zone', { zone: tz })].filter(Boolean).join(' · ')}</p>}
      <PlaceCredit />
    </>
  );
}

/* --- a list --- */

// A list of items: each item's switches as round check boxes before its words, its other fields after;
// added from the row at its foot, taken away with the button at its end, put in order by dragging
// the handle (or with the arrow keys on it). A list the component fills in is only shown.
//
// Words typed at the foot become an item when Enter is pressed or the row is left, and after a pause:
// then the item appears where the words were, with the caret at their end, and typing goes on in it;
// Enter there goes back to the foot for the next item.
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
  // The item the words at the foot became after a pause, being typed on in; and the foot's field.
  const [typing, setTyping] = useState<number | null>(null);
  const foot = useRef<HTMLInputElement | null>(null);

  // Writes `next`, or says what is wrong with it (`quiet`: says nothing). Whether it was written.
  const commit = (next: Fields[], quiet = false) => {
    for (const item of next) {
      const p = itemProblem(m, item);
      if (p) {
        if (!quiet) setProblem(p);
        return false;
      }
    }
    if (m.required && !next.length) {
      if (!quiet) setProblem(t('feed.invalid.required'));
      return false;
    }
    setProblem(null);
    write(next.length ? next : null);
    return true;
  };
  const change = (i: number, field: string, v: FeedValue | null) => {
    if (i >= items.length) return;  // gone since: written while its row went away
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
  // A new item with `words` typed at the foot. `paused`: written after a pause (or as the page goes),
  // quietly; when the foot still has the focus, typing goes on in the new item. Whether it was written.
  const add = (words: string, paused: boolean) => {
    if (!commit([...items, newItem(fields, main, words)], paused)) return false;
    if (paused && main && foot.current && document.activeElement === foot.current) setTyping(items.length);
    return true;
  };
  // Enter in the item being typed on: the foot, for the next one. Whether the focus went there.
  const toFoot = () => {
    if (!foot.current) return false;
    foot.current.focus();
    return true;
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
                  write={v => change(k, main.id, v)} grow follow={typing === k}
                  onEnter={typing === k ? toFoot : undefined} onLeave={() => { if (typing === k) setTyping(null); }} />}
                {rest.map(f => <ItemField key={f.id} field={f} value={item[f.id]} editable={editable} write={v => change(k, f.id, v)} />)}
                {editable && (
                  <IconButton size="sm" variant="ghost" className="fremove" label={t('feed.remove_item')} icon={<Delete16Regular />}
                    onClick={() => commit(items.filter((_, x) => x !== k))} />
                )}
              </li>
            );
          })}
        </ul>
      ) : !editable && (
        <p className="t-cap fempty">{t('feed.list.empty')}</p>
      )}
      {editable && (room ? <AddRow main={main} add={add} label={m.label} input={foot} /> : <p className="t-cap3 ffull">{t('feed.full')}</p>)}
      <Problem text={problem} />
    </>
  );
}

// The list's foot: words typed here become a new item when Enter is pressed or the row is left, and
// after a pause, when the item takes the words as typed so far (spaces at their end too, as more is
// coming) and the typing goes on in it. Escape throws the words away.
function AddRow({ main, add, label, input }: {
  main: FeedModule | undefined;
  add: (words: string, paused: boolean) => boolean;
  label: string;
  input: RefObject<HTMLInputElement | null>;
}) {
  const [text, setText] = useState('');
  const { draft, compose } = useDraft(!!main && !!text.trim(), text, () => {
    const now = () => { if (add(text.replace(/^\s+/, ''), true)) setText(''); };
    // Typing goes on in the new item: it, the emptied foot and the focus moving to the item are drawn
    // in one step, so that the words are never shown twice and no key pressed between lands in the foot.
    if (document.activeElement === input.current) flushSync(now);
    else now();
  });
  if (!main)
    return <Button size="sm" variant="ghost" icon={<Add16Regular />} className="fadd-button" onClick={() => add('', false)}>{t('feed.add')}</Button>;
  const commit = () => {
    draft.forget();
    const words = text.trim();
    if (words && add(words, false)) setText('');
  };
  return (
    <div className="fadd">
      <Add16Regular />
      <input ref={input} aria-label={`${label} ${t('feed.add')}`} placeholder={t('feed.add')} value={text} maxLength={main.length} spellCheck={false}
        {...compose} onChange={e => setText(e.currentTarget.value)} onBlur={commit}
        onKeyDown={e => { if (e.key === 'Enter') commit(); else if (e.key === 'Escape') { draft.forget(); setText(''); } }} />
    </div>
  );
}

// An item's words, written when the field is left or Enter pressed (without the spaces at either
// end), and after a pause (as typed). `follow`: the item the words at the list's foot have just
// become, which takes the focus with the caret at the end of its words; `onEnter` then takes the
// focus elsewhere, saying whether it did. `onLeave`: the field was left.
function ItemText({ field, value, editable, write, grow, follow, onEnter, onLeave }: {
  field: FeedModule;
  value: string;
  editable: boolean;
  write: (v: FeedValue | null) => void;
  grow?: boolean;
  follow?: boolean;
  onEnter?: () => boolean;
  onLeave?: () => void;
}) {
  const [text, setText] = useState(value);
  useEffect(() => setText(value), [value]);
  const self = useRef<HTMLInputElement | null>(null);
  useLayoutEffect(() => {
    const el = self.current;
    if (!follow || !el) return;
    el.focus();
    el.setSelectionRange(el.value.length, el.value.length);
  }, [follow]);
  const { draft, compose } = useDraft(editable && text !== value, text, () => { if (!textProblem(field, text)) write(text ? text : null); });
  if (!editable) return <span className={cx('itext', grow && 'grow')}>{value}</span>;
  const commit = () => {
    draft.forget();
    const words = text.trim();
    if (words === value || textProblem(field, words)) return setText(value);
    write(words ? words : null);
  };
  return (
    <input ref={self} className={cx('itext', grow && 'grow')} aria-label={field.label} placeholder={grow ? undefined : field.label} value={text} maxLength={field.length} spellCheck={false}
      {...compose} onChange={e => setText(e.currentTarget.value)} onBlur={() => { commit(); onLeave?.(); }}
      onKeyDown={e => {
        if (e.key === 'Enter') { if (!onEnter?.()) e.currentTarget.blur(); }
        else if (e.key === 'Escape') { draft.forget(); setText(value); }
      }} />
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
    return <ItemWhen field={f} value={typeof value === 'string' ? value : ''} write={write} />;
  if (f.kind === 'number')
    return <ItemNumber field={f} value={typeof value === 'number' ? value : undefined} write={write} />;
  if (f.kind === 'place') return <span className="ival t-cap">{shown(f, value)}</span>;
  return null;
}

// An item's date or time; a click on it opens the picker. While it has none only an icon that opens the
// picker is there, and that only while the item is pointed at or typed in (feed.css); the field itself
// shows once it has the focus.
function ItemWhen({ field: f, value, write }: { field: FeedModule; value: string; write: (v: FeedValue | null) => void }) {
  const input = useRef<HTMLInputElement | null>(null);
  return (
    <span className={cx('iwhen', !value && 'empty')}>
      <input ref={input} type={f.kind} className="ival" aria-label={f.label} title={f.label} value={value}
        min={f.from || undefined} max={f.to || undefined} onClick={e => e.currentTarget.showPicker()}
        onChange={e => { const v = e.currentTarget.value; if (!v) { if (!f.required) write(null); } else if (!whenProblem(f, v)) write(v); }} />
      {!value && (
        <IconButton size="sm" variant="ghost" label={f.label} icon={f.kind === 'date' ? <CalendarLtr16Regular /> : <Clock16Regular />}
          onClick={() => input.current?.showPicker()} />
      )}
    </span>
  );
}

function ItemNumber({ field: f, value, write }: { field: FeedModule; value: number | undefined; write: (v: FeedValue | null) => void }) {
  const written = value === undefined ? '' : numberText(value);
  const [text, setText] = useState(written);
  useEffect(() => setText(written), [written]);
  const commit = () => {
    draft.forget();
    if (text.trim() === written) return;
    if (!text.trim()) return f.required ? setText(written) : write(null);
    const n = Number(text.trim());
    if (numberProblem(f, n)) return setText(written);
    write(n);
  };
  // After a pause: a number written as it would be shown (not "1." on its way to "1.5"), or nothing
  // where the field may be empty.
  const { draft, compose } = useDraft(text.trim() !== written, text, () => {
    if (!text.trim()) {
      if (!f.required) write(null);
      return;
    }
    const n = Number(text);
    if (!numberProblem(f, n) && numberText(n) === text) write(n);
  });
  return (
    <input className="ival inum" aria-label={f.label} title={f.label} inputMode="decimal" value={text} {...compose}
      onChange={e => setText(e.currentTarget.value)} onBlur={commit} onKeyDown={e => { if (e.key === 'Enter') e.currentTarget.blur(); }} />
  );
}
