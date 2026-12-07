// The panel beside the picture, where a theme is edited on its own page. It shows one level at a
// time, as the selection says: the wallpaper and the list of components; one component; one part
// of it (Components / Clock / Time). The breadcrumbs at its top go back up. Each level is a few
// sections that fold, their values in a grid of labels and controls; a folded section says on its
// heading what values it holds.
import { useCallback, useEffect, useLayoutEffect, useReducer, useRef, useState, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger, Tooltip } from '@fluentui/react-components';
import {
  Add16Regular,
  ArrowClockwise16Regular,
  Dismiss16Regular,
  Play16Regular,
  Stop16Regular,
  Battery1016Regular,
  Checkmark12Filled,
  ChevronDown12Regular,
  ChevronRight12Regular,
  Clock16Regular,
  CopyArrowRight16Regular,
  DeviceEq16Regular,
  Image16Regular,
  MoreHorizontal16Regular,
  MusicNote216Regular,
  Person16Regular,
  PuzzlePiece16Regular,
  ReOrderDotsVertical16Regular,
  Timer16Regular,
  Warning16Regular,
} from '@fluentui/react-icons';
import { ARRIVE, calm } from '../motion';
import { greetingUrl, musicUrl, ORIGIN, send, wallpaperUrl } from '../native';
import { clearValues, edit, liveSet, pv, setValue, setValues, subscribePreview } from '../preview';
import { t as tr } from '../i18n';
import { getState, instOf, openDialog, openFeed, partsOn, select, setState, showSoundSettings, useStore } from '../store';
import type { Greeting, Group, Instance, Music, Part, SceneControls, Setting, WallpaperHealth } from '../types';
import { Button, Crumbs, cx, IconButton, ResetButton, Select, Switch } from '../ui/controls';
import { useDraft } from './draft';
import { AdjustmentField, ChoiceField, NumberField, Prop, SettingField, ToggleField, viewFor, writer, type View } from './fields';
import { FocusField, hasFocus } from './FocusMark';
import { adjustment, centreOf, clamp, geometry, offsetsTurnedTo, placeCentre, roundTo, shownOffset, SIZE_STEP, wholePlacement } from './geometry';
import { SummaryContext, summarise, useSummary, type Report, type Said } from './summary';
import { OrderItems, OrderMenu, useReorder, type MenuAt } from './stacking';

const COMMON_TEXT = ['show', 'font', 'weight', 'size', 'color', 'opacity'];
// A backdrop's corners and padding shape a plate; a glow has neither.
const PLATE_ONLY = ['radius', 'padding-x', 'padding-y'];

/* --- sections that fold --- */
// Which sections are open stays as the person left it while the window is open, so going from one
// component to another does not fold and unfold them again.
const openSections = new Map<string, Set<string>>();
function useSections(scope: string, initial: string[]) {
  const [open, setOpen] = useState<Set<string>>(() => openSections.get(scope) ?? new Set(initial));
  return {
    isOpen: (v: string) => open.has(v),
    toggle: (v: string) => {
      const next = new Set(open);
      if (!next.delete(v)) next.add(v);
      openSections.set(scope, next);
      setOpen(next);
    },
  };
}
type Sections = ReturnType<typeof useSections>;

// A card: its heading folds it. Folded, the fields inside are still drawn, hidden, so that the
// heading can say the values they show (summary.ts).
function Section({ value, title, sections, children }: { value: string; title: string; sections?: Sections; children: ReactNode }) {
  const open = sections ? sections.isOpen(value) : true;
  const said = useRef(new Map<string, Said>());
  const [summary, setSummary] = useState('');
  const report = useCallback<Report>((id, s) => {
    const all = said.current;
    if (s) all.set(id, s);
    else if (!all.delete(id)) return;
    const text = summarise(all.values());
    setSummary(was => (was === text ? was : text));
  }, []);
  return (
    <section className={cx('sec', !open && 'closed')}>
      <button type="button" className="sec-h" aria-expanded={open} onClick={() => sections?.toggle(value)}>
        <span className="tt">{title}</span>
        {!open && summary && <span className="sec-sum ellipsis num" title={summary}>{summary}</span>}
        <ChevronDown12Regular />
      </button>
      <div className="sec-b" hidden={!open}>
        <SummaryContext.Provider value={report}>{children}</SummaryContext.Provider>
      </div>
    </section>
  );
}

// Says `text` on the heading of the section it is in, where no field does: the wallpaper's name, a
// component in the list.
function Says({ text }: { text: string | null }) {
  const ref = useSummary<HTMLSpanElement>(text);
  return <span ref={ref} hidden />;
}

// A row that opens something: a part, a layer. A part that can be left out has its switch near the
// row's end, as a component has in the list of components; the chevron after it still says that
// the row opens, and opens it too.
function OpenRow({ title, detail, onOpen, shown, onShow }: { title: string; detail?: string; onOpen: () => void; shown?: boolean; onShow?: (on: boolean) => void }) {
  const said = useSummary<HTMLDivElement>(onShow && !shown ? null : title);
  return (
    <div ref={said} className="item">
      <button type="button" className="go" onClick={onOpen}>
        <span className="tx">
          <span className="ellipsis">{title}</span>
          {detail && <small className="ellipsis">{detail}</small>}
        </span>
        {!onShow && <ChevronRight12Regular className="chev" />}
      </button>
      {onShow && (
        <>
          <Switch checked={!!shown} label={tr('inspector.show_named', { name: title })} onChange={onShow} />
          {/* Only for the pointer: the name before it is the row's button for the keyboard. */}
          <span className="chev-after" aria-hidden="true" onClick={onOpen}><ChevronRight12Regular className="chev" /></span>
        </>
      )}
    </div>
  );
}

const BUILT_IN_ICONS: Record<string, ReactNode> = {
  clock: <Clock16Regular />,
  battery: <Battery1016Regular />,
  media: <MusicNote216Regular />,
  countdown: <Timer16Regular />,
  spectrum: <DeviceEq16Regular />,
};

/* --- the panel --- */
export function Inspector() {
  const s = useStore();
  const sel = s.sel;
  const inst = instOf(sel.inst);
  const depth = !inst ? 0 : sel.part ? 2 : inst.id === 'wallpaper' ? 0 : 1;
  const key = `${sel.inst ?? ''}/${sel.part ?? ''}`;
  const content = useRef<HTMLDivElement>(null);
  const shownDepth = useRef(depth);
  const shownKey = useRef(key);
  // Going down a level slides in from the right, going up from the left.
  useLayoutEffect(() => {
    if (key !== shownKey.current && content.current && !calm()) {
      const dx = depth > shownDepth.current ? 16 : depth < shownDepth.current ? -16 : 0;
      content.current.animate([{ opacity: 0, transform: `translateX(${dx}px)` }, { opacity: 1, transform: 'none' }], { duration: 180, easing: ARRIVE });
      content.current.parentElement?.scrollTo({ top: 0 });
    }
    shownDepth.current = depth;
    shownKey.current = key;
  }, [key, depth]);

  let view: ReactNode;
  if (inst && sel.part?.startsWith('g:')) view = <GroupView inst={inst as Instance} id={sel.part.slice(2)} />;
  else if (inst && sel.part && inst.id === 'wallpaper' && inst.parts?.find(p => p.key === sel.part)?.page) view = <PluginPartView partKey={sel.part} />;
  else if (inst && inst.id === 'wallpaper' && sel.part?.startsWith('m:')) view = <SceneMenuView first={sel.part.slice(2)} />;
  else if (inst && sel.part) view = <PartView inst={inst} partKey={sel.part} />;
  else if (inst && inst.id !== 'wallpaper') view = <InstanceView inst={inst as Instance} />;
  else view = <Overview />;
  return (
    <aside className="inspector" aria-label={tr('inspector.label')}>
      <div ref={content}>{view}</div>
    </aside>
  );
}

/* --- the wallpaper and the components --- */
// Under a component's name: only what is worth knowing, that it is missing or who made it; that it
// is built in, hidden or changed shows elsewhere (its switch, the reset buttons).
const describe = (i: Instance) =>
  i.missing ? tr('inspector.missing') : !i.builtIn && i.author ? tr('inspector.by', { author: i.author }) : '';

// The list names each component; it says more only of one whose file is missing.
const brief = (i: Instance) => (i.missing ? tr('inspector.missing') : '');

// A scene's settings under the headings of its own groups, leaving out those of a group that is a
// page of its own (sceneMenus).
const sceneFields = (settings: Setting[]) => wallpaperFields(settings.filter(st => !st.menu), true);

// A scene's or a plugin's settings in their order, leaving out those another setting hides. A web
// wallpaper's notes are words among them, with nothing to set. Switches with a picture (a plugin's
// rooms) next to each other are one grid of tiles, ticked while on, as pictures are chosen elsewhere
// (dialogs.css .pick), on the theme page and on a page of its own alike. With `headings` each group's name stands above its
// settings; a page of its own is one group, named in its crumbs, so it has none.
function wallpaperFields(settings: Setting[], headings: boolean) {
  const out: ReactNode[] = [];
  let group = '';
  let tiles: Setting[] = [];
  const flush = () => {
    if (!tiles.length) return;
    out.push(<SettingTiles key={'tiles:' + tiles[0].id} settings={tiles} label={group} />);
    tiles = [];
  };
  for (const st of settings) {
    if (st.shown === false) continue;
    if ((st.group ?? '') !== group) {
      flush();
      group = st.group ?? '';
      if (group && headings) out.push(<div key={'group:' + st.id} className="pgroup t-group">{group}</div>);
    }
    if (st.kind === 'toggle' && st.image) {
      tiles.push(st);
      continue;
    }
    flush();
    if (st.kind === 'note') {
      out.push(<p key={st.id} className="inote pnote selectable">{st.label}</p>);
      continue;
    }
    out.push(<SettingField key={st.id} instId="wallpaper" setting={st} onReset={() => clearValues('wallpaper', [st.id])} />);
  }
  flush();
  return out;
}

// A plugin's groups that are pages of their own (plugin.h <group menu="yes">): each a row that opens
// it, named by its first setting, while any setting in it is offered.
function sceneMenus(settings: Setting[]) {
  const out: { first: string; label: string; settings: Setting[] }[] = [];
  for (const st of settings) {
    if (!st.menu) continue;
    const last = out[out.length - 1];
    if (last && last.label === (st.group ?? '')) last.settings.push(st);
    else out.push({ first: st.id, label: st.group ?? '', settings: [st] });
  }
  return out.filter(m => m.settings.some(st => st.shown !== false));
}

function SceneMenus({ settings }: { settings: Setting[] }) {
  const menus = sceneMenus(settings);
  if (!menus.length) return null;
  return (
    <div className="list">
      {menus.map(m => <OpenRow key={m.first} title={m.label} onOpen={() => select('wallpaper', 'm:' + m.first)} />)}
    </div>
  );
}

/* --- a plugin's group that is a page of its own, opened from its row --- */
function SceneMenuView({ first }: { first: string }) {
  const sections = useSections('scene-menu', ['look']);
  const settings = getState().open?.wallpaper.scene?.settings ?? [];
  const menu = sceneMenus(settings).find(m => m.first === first);
  if (!menu) return null;
  const keys = menu.settings.map(st => st.id);
  const crumbs = [{ label: tr('inspector.wallpaper'), go: () => select(null) }, { label: menu.label }];
  return (
    <>
      <div className="ihead">
        <div className="top"><Crumbs label={tr('inspector.crumbs')} items={crumbs} /></div>
      </div>
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <PluginSoundOff settings={menu.settings} />
        <div className="props">{wallpaperFields(menu.settings, false)}</div>
      </Section>
      <div className="ifoot">
        <Button size="sm" disabled={!menu.settings.some(st => st.modified)} onClick={() => clearValues('wallpaper', keys)}>{tr('inspector.reset_part', { name: menu.label })}</Button>
      </div>
    </>
  );
}

function SettingTiles({ settings, label }: { settings: Setting[]; label: string }) {
  return (
    <div className="pictures ptiles" role="group" aria-label={label || undefined}>
      {settings.map(st => {
        const on = st.value === 'on';
        return (
          <button key={st.id} type="button" className={cx('pick', on && 'on')} role="switch" aria-checked={on}
            title={st.detail || undefined} onClick={() => writer('wallpaper', st.id)(on ? 'off' : 'on')}>
            {/* Named on its section's heading while it is on, as a switch is. */}
            <Says text={on ? st.label : null} />
            <span className="picbox">
              <img className="pic" src={ORIGIN + st.image} alt="" draggable={false} />
              <span className="tick" aria-hidden="true">{on && <Checkmark12Filled />}</span>
            </span>
            <span className="ellipsis">{st.label}</span>
          </button>
        );
      })}
    </div>
  );
}

/* --- sound --- */
// Something on this page would play sound that the settings switch off: says so, and goes to the
// setting that does.
function SoundOff({ text, what }: { text: string; what: 'sound' | 'video-sound' | 'greeting-sound' }) {
  return (
    <div className="notice" role="status">
      <Warning16Regular />
      <span>{text}</span>
      <Button size="sm" onClick={() => showSoundSettings(what)}>{tr('notice.sound_off.go')}</Button>
    </div>
  );
}

// The same of a plugin, whose own sound plays only while AnimeLogon's does: over its settings on the
// theme's page, and on the page of its own that has the sound's, from the moment one of them turns
// sound on. The background music's switch is not the plugin's.
function PluginSoundOff({ settings }: { settings: Setting[] }) {
  const s = useStore();
  if (s.lib!.settings.audio.enabled || !settings.some(st => st.sound && st.shown !== false)) return null;
  return <SoundOff what="sound" text={tr('notice.sound_off.plugin')} />;
}

const seconds = (n: number) => (n > 0 ? tr('inspector.greeting.seconds', { n: n.toFixed(1) }) : '');
// How long a sound plays: seconds under a minute, minutes and seconds (4:22) from one up.
const duration = (n: number) => {
  if (n < 60) return seconds(n);
  const whole = Math.round(n);
  return `${Math.floor(whole / 60)}:${String(whole % 60).padStart(2, '0')}`;
};

// Listening to a sound, in the box where a component row has its icon.
function ListenBox({ label, playing, onClick }: { label: string; playing: boolean; onClick: () => void }) {
  return (
    <Tooltip content={label} relationship="label" withArrow={false}>
      <button type="button" className={cx('ic', 'listen', playing && 'on')} aria-label={label} onClick={onClick}>
        {playing ? <Stop16Regular /> : <Play16Regular />}
      </button>
    </Tooltip>
  );
}

// The sound played once the desktop is up after every sign-in and unlock: on or off, how loud, and the
// sounds one is drawn from each time, never the same twice in a row.
function GreetingView({ g }: { g: Greeting }) {
  const s = useStore();
  const a = s.lib!.settings.audio;
  const theme = s.open!.id;
  const [playing, setPlaying] = useState<string | null>(null);
  const player = useRef<HTMLAudioElement | null>(null);
  useEffect(() => () => player.current?.pause(), []);
  const listen = (ref: string) => {
    player.current?.pause();
    if (playing === ref) {
      setPlaying(null);
      return;
    }
    const el = new Audio(greetingUrl(theme, ref));
    el.volume = Math.min(1, Math.max(0, g.volume));
    el.onended = () => setPlaying(p => (p === ref ? null : p));
    void el.play().catch(() => setPlaying(null));
    player.current = el;
    setPlaying(ref);
  };
  const remove = (ref: string) => {
    if (playing === ref) listen(ref);
    edit('greetingSounds', { sounds: g.sounds.filter(x => x.ref !== ref).map(x => x.ref) });
  };
  const off = !a.enabled ? 'sound' : !a.greeting ? 'greeting-sound' : null;
  const modified = g.onModified || g.volumeModified || g.soundsModified;
  return (
    <>
      {g.on && g.sounds.length > 0 && off && (
        <SoundOff what={off} text={tr(off === 'sound' ? 'notice.sound_off.greeting' : 'notice.sound_off.greeting_source')} />
      )}
      <div className="props">
        <ToggleField id="greeting-on" label={tr('inspector.greeting.on')} detail={tr('inspector.greeting.detail')} value={g.on}
          modified={g.onModified} write={on => edit('greeting', { on })} onReset={() => edit('greeting', { on: !g.on })} />
        {g.on && (
          <NumberField id="greeting-volume" label={tr('inspector.greeting.volume')} min={0} max={1} step={0.01} value={String(g.volume)}
            modified={g.volumeModified} view={{ factor: 100, digits: 0, unit: () => '%' }}
            write={(v, gesture) => edit('greetingVolume', { value: v, ...(gesture ? { gesture } : {}) })}
            onReset={() => edit('greetingVolume', { value: g.ownVolume })} />
        )}
      </div>
      {g.sounds.length > 0 ? (
        <div className="list">
          {g.sounds.map(x => (
            <div key={x.ref} className="item sound">
              <ListenBox label={tr(playing === x.ref ? 'inspector.greeting.stop' : 'inspector.greeting.listen', { name: x.label })}
                playing={playing === x.ref} onClick={() => listen(x.ref)} />
              <span className="tx">
                <span className="ellipsis">{x.label}</span>
                <small className="ellipsis">{[seconds(x.seconds), x.scene ? tr('inspector.greeting.from_scene') : ''].filter(Boolean).join(' · ')}</small>
              </span>
              <IconButton size="sm" label={tr('inspector.greeting.remove', { name: x.label })} icon={<Dismiss16Regular />} onClick={() => remove(x.ref)} />
            </div>
          ))}
        </div>
      ) : (
        <p className="inote">{tr('inspector.greeting.empty')}</p>
      )}
      <div className="adds">
        <Button size="sm" variant="ghost" icon={<Add16Regular />} disabled={g.sounds.length >= 16} onClick={() => send('greetingImport')}>
          {tr('inspector.greeting.add')}
        </Button>
        {g.offered.length > 0 && (
          <Menu positioning="below-start">
            <MenuTrigger disableButtonEnhancement>
              <Button size="sm" variant="ghost" icon={<MusicNote216Regular />} disabled={g.sounds.length >= 16}>{tr('inspector.greeting.add_scene')}</Button>
            </MenuTrigger>
            <MenuPopover>
              <MenuList>
                {g.offered.map(x => (
                  <MenuItem key={x.ref} onClick={() => edit('greetingAdd', { ref: x.ref })}>{x.label}{x.seconds > 0 ? ` (${seconds(x.seconds)})` : ''}</MenuItem>
                ))}
              </MenuList>
            </MenuPopover>
          </Menu>
        )}
        {modified && <ResetButton label={tr('inspector.greeting.reset')} onClick={() => edit('greetingReset')} />}
      </div>
    </>
  );
}

// What the lock screen plays while it shows this theme -- the user's own audio files, the theme's own
// music, or its wallpaper's audio -- and how loud. Two or more files play one after another, drawn at
// random and never the same one twice in a row.
function MusicView({ m, web }: { m: Music; web: boolean }) {
  const s = useStore();
  const a = s.lib!.settings.audio;
  const theme = s.open!.id;
  // What is being listened to: a file's id, 'video' for the wallpaper's audio, or nothing.
  const [playing, setPlaying] = useState<string | null>(null);
  const player = useRef<HTMLAudioElement | null>(null);
  useEffect(() => () => player.current?.pause(), []);
  const files = m.source === 'file' ? m.tracks.map(x => x.file) : [];
  // What it plays changed: what was playing stops.
  useEffect(() => {
    player.current?.pause();
    player.current = null;
    setPlaying(null);
  }, [m.source, files.join(','), m.video]);
  useEffect(() => {
    if (player.current) player.current.volume = Math.min(1, Math.max(0, m.volume));
  }, [m.volume]);
  // One file, or the wallpaper's audio, loops as it does on the lock screen; one of several plays once.
  const listen = (what: string) => {
    player.current?.pause();
    if (playing === what) {
      setPlaying(null);
      return;
    }
    const el = new Audio(musicUrl(theme, what === 'video' ? 'video:' + m.video : what));
    el.loop = what === 'video' || files.length === 1;
    el.volume = Math.min(1, Math.max(0, m.volume));
    el.onended = () => setPlaying(p => (p === what ? null : p));
    void el.play().catch(() => setPlaying(null));
    player.current = el;
    setPlaying(what);
  };
  const remove = (file: string) => {
    if (playing === file) listen(file);
    const rest = files.filter(f => f !== file);
    edit('music', { ref: rest.length ? rest.join(',') : 'none' });
  };
  // The theme's own files, and whether they are what plays; the user's own otherwise.
  const ownFiles = m.ownTracks.map(x => x.file).join(',');
  const playsOwn = m.source === 'file' && files.join(',') === ownFiles;
  const count = (n: number, one: string, several: 'inspector.music.own.several' | 'inspector.music.mine.several') =>
    n > 1 ? tr(several, { n: String(n) }) : one;
  const options = [
    ...(m.ownTracks.length ? [{ value: m.own, label: count(m.ownTracks.length, tr('inspector.music.own'), 'inspector.music.own.several') }] : []),
    ...(m.videoHasSound ? [{ value: 'video', label: tr(web ? 'inspector.music.page' : 'inspector.music.video') }] : []),
    ...(m.source === 'file' && !playsOwn
      ? [{ value: files.join(','), label: count(files.length, m.tracks[0]?.label ?? '', 'inspector.music.mine.several') }]
      : []),
    { value: 'none', label: tr('inspector.music.none') },
  ];
  const value = m.source !== 'file' ? m.source : playsOwn ? m.own : files.join(',');
  const videoName = tr(web ? 'inspector.music.page' : 'inspector.music.video');
  // A web wallpaper's sound is its page's own, which only the page plays: it is heard in the lock-screen
  // preview with its sound on, not here.
  const pageSound = web && m.source === 'video';
  const off = m.source === 'none' ? null : !a.enabled ? 'sound' : !a.video ? 'video-sound' : null;
  const full = files.length >= 32;
  return (
    <>
      {off && <SoundOff what={off} text={tr(off === 'sound' ? 'notice.sound_off.music' : 'notice.sound_off.music_source')} />}
      <div className="props">
        <Prop id="music-source" label={tr('inspector.music.source')} detail={tr('inspector.music.source.detail')} modified={m.modified}
          onReset={() => edit('music', { ref: m.own })} summary={options.find(o => o.value === value)?.label}>
          <Select id="music-source" label={tr('inspector.music.source')} size="sm" options={options} value={value} onChange={v => edit('music', { ref: v })} />
          {m.source === 'video' && !pageSound && (
            <IconButton size="sm" label={tr(playing === 'video' ? 'inspector.greeting.stop' : 'inspector.greeting.listen', { name: videoName })}
              icon={playing === 'video' ? <Stop16Regular /> : <Play16Regular />} onClick={() => listen('video')} />
          )}
        </Prop>
        {pageSound && <div className="pmore inote">{tr('inspector.music.page.listen')}</div>}
        {m.source !== 'none' && (
          <NumberField id="music-volume" label={tr('inspector.music.volume')} min={0} max={1} step={0.01} value={String(m.volume)}
            modified={m.volumeModified} view={{ factor: 100, digits: 0, unit: () => '%' }}
            write={(v, gesture) => edit('musicVolume', { value: v, ...(gesture ? { gesture } : {}) })}
            onReset={() => edit('musicVolume', { value: m.ownVolume })} />
        )}
        {m.source === 'file' && (
          <NumberField id="music-crossfade" label={tr('inspector.music.crossfade')} detail={tr('inspector.music.crossfade.detail')} min={0} max={5}
            step={0.1} value={String(m.crossfade)} modified={m.crossfadeModified} view={{ factor: 1, digits: 1, unit: () => tr('unit.seconds') }}
            write={(v, gesture) => edit('musicCrossfade', { value: v, ...(gesture ? { gesture } : {}) })}
            onReset={() => edit('musicCrossfade', { value: m.ownCrossfade })} />
        )}
      </div>
      {/* The files, across the card as a greeting's sounds are, the button that adds more under them. */}
      {m.source === 'file' && (
        <div className="list">
          {m.tracks.map(x => (
            <div key={x.file} className="item sound">
              <ListenBox label={tr(playing === x.file ? 'inspector.greeting.stop' : 'inspector.greeting.listen', { name: x.label })}
                playing={playing === x.file} onClick={() => listen(x.file)} />
              <span className="tx">
                <span className="ellipsis">{x.label}</span>
                <small className="ellipsis">{x.seconds > 0 ? duration(x.seconds) : ''}</small>
              </span>
              <IconButton size="sm" label={tr('inspector.music.remove', { name: x.label })} icon={<Dismiss16Regular />} onClick={() => remove(x.file)} />
            </div>
          ))}
        </div>
      )}
      {files.length > 1 && <p className="inote">{tr('inspector.music.shuffle')}</p>}
      {m.source === 'none' && <p className="inote">{tr('inspector.music.empty')}</p>}
      <div className="adds">
        <Button size="sm" variant="ghost" icon={<Add16Regular />} disabled={full} onClick={() => send('musicImport')}>{tr('inspector.music.add')}</Button>
        {(m.modified || m.volumeModified || m.crossfadeModified) && <ResetButton label={tr('inspector.music.reset')} onClick={() => edit('musicReset')} />}
      </div>
    </>
  );
}

// Whether the theme's web wallpaper takes clicks on the logon screen: what a click does then, or that
// the lock screen's content takes no input at all while that setting is off.
function InteractiveField({ on }: { on: boolean }) {
  const s = useStore();
  const blocked = !s.lib?.settings.componentInput;
  return (
    <ToggleField id="wp-interactive" label={tr('web.interactive')} value={on} modified={on}
      detail={tr(blocked ? 'web.interactive.blocked' : on ? 'web.interactive.on' : 'web.interactive.off')}
      write={v => edit('interactive', { on: v })} onReset={() => edit('interactive', { on: false })} />
  );
}

// What the theme's web wallpaper shows where its page does not run -- before the lock screen starts it,
// behind the sign-in box, on the theme's card: the page's first frame once it has loaded, or a frame of
// the preview the person chose (theme.<id>.still), which the window keeps as a library picture.
function StillField({ chosen }: { chosen: boolean }) {
  return (
    <Prop label={tr('web.still')} detail={tr(chosen ? 'web.still.chosen' : 'web.still.first')} modified={chosen}
      onReset={() => edit('stillReset')}>
      <Button size="sm" variant="ghost" icon={<Image16Regular />} onClick={() => send('stillTake')}>{tr('web.still.take')}</Button>
    </Prop>
  );
}

// A scene, web wallpaper or plugin the logon screen stopped after it failed there: whether that was the last
// lock or three in a row, when and why; once it shows only its still picture, a way to have the next
// lock try it again (the administrator's prompt, --retry-wallpaper).
function HealthNote({ id, health }: { id: string; health: WallpaperHealth }) {
  const when = health.when.replace('T', ' ').slice(0, 16);
  const detail = [when, health.why].filter(Boolean).join(' · ');
  return (
    <div className="ihealth">
      <p className="warn"><Warning16Regular />{health.stopped ? tr('inspector.health.stopped') : tr('inspector.health.failed', { n: health.failures })}</p>
      {detail && <p className="t-cap selectable">{detail}</p>}
      {health.stopped && (
        <div className="adds">
          <Button size="sm" variant="ghost" icon={<ArrowClockwise16Regular />} onClick={() => send('retryWallpaper', { id })}>{tr('inspector.health.retry')}</Button>
        </div>
      )}
    </div>
  );
}

function Overview() {
  const s = useStore();
  const sections = useSections('overview', ['wallpaper', 'components', 'wake', 'music', 'greeting']);
  const t = s.open!, wp = t.wallpaper, scene = wp.scene;
  const full = t.room <= 0;
  const others = s.lib!.themes.some(x => x.id !== t.id);
  return (
    <>
      <div className="ihead">
        <div className="top"><h2 className="ititle ellipsis">{t.name}</h2></div>
      </div>
      <Section value="wallpaper" title={tr('inspector.wallpaper')} sections={sections}>
        <div className="wp">
          <Says text={wp.name} />
          <img className="pic" src={wallpaperUrl(wp.ref)} alt="" draggable={false} />
          <div className="tx">
            <span className="nm ellipsis">{wp.name}</span>
            <span className="t-cap3 ellipsis num">{wp.meta}</span>
          </div>
          {wp.modified && <ResetButton label={tr('inspector.wallpaper.reset')} onClick={() => edit('wallpaper', { ref: t.ownWallpaper })} />}
          {/* A plugin's theme keeps its plugin (app/src/library.h PluginOf). */}
          {!t.plugin && <Button size="sm" onClick={() => openDialog({ kind: 'wallpaper' })}>{tr('inspector.wallpaper.change')}</Button>}
        </div>
        {wp.health && <HealthNote id={wp.ref} health={wp.health} />}
        {scene?.plugin && <PluginSoundOff settings={scene.settings} />}
        {wp.kind !== 'none' && (
          <div className="props">
            {(wp.kind === 'video' || wp.kind === 'image') && (
              <ChoiceField id="wp-fit" label={tr('inspector.fit')} detail={tr('inspector.fit.detail')} value={t.fit} modified={t.fitModified}
                options={[{ value: 'fill', label: tr('inspector.fit.fill') }, { value: 'fit', label: tr('inspector.fit.fit') }, { value: 'stretch', label: tr('inspector.fit.stretch') }]}
                write={v => edit('fit', { value: v })} onReset={() => edit('fit', { value: t.ownFit })} />
            )}
            {hasFocus(t) && <FocusField />}
            <NumberField id="wp-brightness" label={tr('inspector.brightness')} detail={tr('inspector.brightness.detail')} min={0.1} max={1} step={0.01}
              value={String(t.brightness)} modified={t.brightnessModified} view={{ factor: 100, digits: 0, unit: () => '%' }}
              write={(v, gesture) => edit('brightness', { value: v, ...(gesture ? { gesture } : {}) })}
              onReset={() => edit('brightness', { value: t.ownBrightness })} />
            <NumberField id="wp-blur" label={tr('inspector.blur')} detail={tr('inspector.blur.detail')} min={0} max={5} step={0.1}
              value={String(t.blur)} modified={t.blurModified} view={{ factor: 1, digits: 1, unit: () => tr('unit.screen_height') }}
              write={(v, gesture) => edit('blur', { value: v, ...(gesture ? { gesture } : {}) })}
              onReset={() => edit('blur', { value: t.ownBlur })} />
            {wp.kind === 'video' && (
              <NumberField id="wp-crossfade" label={tr('inspector.crossfade')} detail={tr('inspector.crossfade.detail')} min={0} max={5} step={0.1}
                value={String(t.crossfade)} modified={t.crossfadeModified} view={{ factor: 1, digits: 1, unit: () => tr('unit.seconds') }}
                write={(v, gesture) => edit('crossfade', { value: v, ...(gesture ? { gesture } : {}) })}
                onReset={() => edit('crossfade', { value: t.ownCrossfade })} />
            )}
            {scene?.web && <InteractiveField on={!!scene.interactive} />}
            {scene?.web && <StillField chosen={!!scene.chosenStill} />}
            {scene && sceneFields(scene.settings)}
          </div>
        )}
        {scene && <SceneMenus settings={scene.settings} />}
        {scene && scene.static && <p className="inote">{tr('inspector.scene_static')}</p>}
        {scene && scene.parts.some(p => !p.page) && (
          <div className="list">
            {scene.parts.filter(p => !p.page).map(p => (
              <div key={p.key} className="item">
                <button type="button" className="go" onClick={() => select('wallpaper', p.key)}>
                  <span className="ic"><Image16Regular /></span>
                  <span className="tx">
                    <span className="ellipsis">{p.label}</span>
                  </span>
                  <ChevronRight12Regular className="chev" />
                </button>
              </div>
            ))}
          </div>
        )}
      </Section>
      <Section value="components" title={tr('inspector.components')} sections={sections}>
        {s.themePage === 'sign-in' ? <SignInList /> : (<>
        <ComponentList />
        <div className="adds">
          <Button size="sm" variant="ghost" icon={<Add16Regular />} disabled={full} onClick={() => setState({ adding: true, addHover: null })}>{tr('inspector.add')}</Button>
          {/* The same components on other themes, which keep their own wallpapers. Once: they do
              not follow later edits. */}
          {others && (
            <Button size="sm" variant="ghost" icon={<CopyArrowRight16Regular />} disabled={!t.instances.length} onClick={() => openDialog({ kind: 'copyComponents' })}>{tr('inspector.copy_components')}</Button>
          )}
        </div>
        {full && <p className="inote">{tr('inspector.full')}</p>}
        </>)}
      </Section>
      {/* How the lock screen gives way to the sign-in screen when a key or a click wakes it. The
          lock-screen preview plays it. */}
      <Section value="wake" title={tr('inspector.wake')} sections={sections}>
        <div className="props">
          <ChoiceField id="wake-style" label={tr('inspector.wake.effect')} detail={tr('inspector.wake.effect.detail')} value={t.wake} modified={t.wakeModified}
            options={[{ value: 'fade', label: tr('inspector.wake.fade') }, { value: 'zoom', label: tr('inspector.wake.zoom') }, { value: 'slide', label: tr('inspector.wake.slide') }, { value: 'cut', label: tr('inspector.wake.cut') }]}
            write={v => edit('wake', { value: v })} onReset={() => edit('wake', { value: t.ownWake })} />
          {t.wake !== 'cut' && (
            <NumberField id="wake-seconds" label={tr('inspector.duration')} min={0.1} max={2} step={0.05} value={String(t.wakeSeconds)} modified={t.wakeSecondsModified}
              view={{ factor: 1, digits: 2, unit: () => tr('unit.seconds') }}
              write={(v, gesture) => edit('wakeSeconds', { value: v, ...(gesture ? { gesture } : {}) })}
              onReset={() => edit('wakeSeconds', { value: t.ownWakeSeconds })} />
          )}
        </div>
      </Section>
      <Section value="music" title={tr('inspector.music')} sections={sections}>
        {/* The logon screen plays no background music with a plugin, which plays its own sound (overlay/src/plan.cpp). */}
        {t.plugin ? <p className="inote">{tr('inspector.music.plugin')}</p> : <MusicView m={t.music} web={!!scene?.web} />}
      </Section>
      <Section value="greeting" title={tr('inspector.greeting')} sections={sections}>
        <GreetingView g={t.greeting} />
      </Section>
    </>
  );
}

// The theme's components, the one drawn over the others first. Under the pointer a row's icon box
// becomes its grip, which drags it to another place in that order (stacking.tsx); its right button
// opens the commands that change the order.
function ComponentList() {
  const s = useStore();
  const t = s.open!;
  const byId = new Map(t.instances.map(i => [i.id, i]));
  const r = useReorder(t.instances.map(i => i.id));
  const [menu, setMenu] = useState<MenuAt | null>(null);
  const hoverOn = (id: string, on: boolean) => {
    if (r.dragging) return;
    setState({ hover: on ? { inst: id, pk: null } : getState().hover?.inst === id ? null : getState().hover });
  };
  return (
    <>
      <div ref={r.list} className={cx('list', r.dragging && 'reordering')}>
        {r.rows.map(id => {
          const i = byId.get(id);
          if (!i) return null;
          const moved = r.shift(id);
          return (
            <div key={id} data-row={id} className={cx('item', s.hover?.inst === id && 'hover', moved.lifted && 'lifted')}
              style={moved.transform ? { transform: moved.transform } : undefined}
              onPointerEnter={() => hoverOn(id, true)} onPointerLeave={() => hoverOn(id, false)}
              onContextMenu={e => { e.preventDefault(); setMenu({ x: e.clientX, y: e.clientY, id }); }}>
              <Says text={i.visible ? i.label : null} />
              <button type="button" className="ic grip" aria-label={tr('inspector.order.grip', { name: i.label })} title={tr('inspector.order.grip.tip')}
                onPointerDown={e => r.grab(e, id)} onKeyDown={e => r.key(e, id)} onClick={() => r.clicked() && select(id)}>
                <span className="glyph">{(i.builtIn && BUILT_IN_ICONS[i.ref]) || <PuzzlePiece16Regular />}</span>
                <ReOrderDotsVertical16Regular className="dots" />
              </button>
              <button type="button" className="go" onClick={() => select(id)}>
                <span className="tx">
                  <span className="ellipsis">{i.label}</span>
                  {brief(i) && <small className="ellipsis">{brief(i)}</small>}
                </span>
              </button>
              <Switch checked={i.visible} label={tr('inspector.show_named', { name: i.label })} onChange={on => edit('visible', { instance: i.id, on })} />
            </div>
          );
        })}
      </div>
      <OrderMenu at={menu} onClose={() => setMenu(null)} />
    </>
  );
}

// What is on the sign-in page: the parts the plugin's program draws there, which the person moves
// and sizes as components but neither adds, hides nor removes. The plugin's own settings for them
// are among the wallpaper's.
function SignInList() {
  const s = useStore();
  const parts = partsOn('sign-in');
  const addable = (s.open?.wallpaper.scene?.addable ?? []).filter(a => a.page === 'sign-in');
  const hoverOn = (key: string, on: boolean) =>
    setState({ hover: on ? { inst: 'wallpaper', pk: key } : getState().hover?.pk === key ? null : getState().hover });
  return (
    <>
      <div className="list">
        {parts.map(p => (
          <div key={p.key} className={cx('item', s.hover?.inst === 'wallpaper' && s.hover.pk === p.key && 'hover')}
            onPointerEnter={() => hoverOn(p.key, true)} onPointerLeave={() => hoverOn(p.key, false)}>
            <button type="button" className="go" onClick={() => select('wallpaper', p.key)}>
              <span className="ic"><Person16Regular /></span>
              <span className="tx">
                <span className="ellipsis">{p.label}</span>
                <small className="ellipsis">{tr(p.auto ? 'inspector.part.auto' : 'inspector.part.placed')}</small>
              </span>
              <ChevronRight12Regular className="chev" />
            </button>
          </div>
        ))}
      </div>
      {/* A part there is room for another of, such as a second character. */}
      {addable.length > 0 && (
        <div className="adds">
          {addable.map(a => (
            <Button key={a.part} size="sm" variant="ghost" icon={<Add16Regular />} onClick={() => edit('addPart', { part: a.part })}>
              {tr('inspector.part.add', { name: a.label })}
            </Button>
          ))}
        </div>
      )}
      <p className="inote">{tr('inspector.sign_in.note')}</p>
    </>
  );
}

/* --- a format 2 component's settings, laid out as its <settings> is --- */
// The settings in the order written, each switch with those written in it under it while it is in
// their state -- on, or off for those written while="off" -- and each choice with those written in
// the option chosen.
function settingFields(inst: Instance, list: Setting[], viewKey?: (st: Setting) => string | undefined) {
  const out: ReactNode[] = [];
  for (const st of list) {
    if (st.parent) continue;
    out.push(<SettingField key={st.id} instId={inst.id} setting={st} viewKey={viewKey?.(st)} onReset={k => clearValues(inst.id, k)} />);
    if (st.kind !== 'toggle' && st.kind !== 'choice') continue;
    const shown = (c: Setting) => (st.kind === 'toggle' ? (st.value === 'on') !== !!c.whileOff : c.whileOption === st.value);
    for (const c of list)
      if (c.parent === st.id && shown(c))
        out.push(<SettingField key={c.id} instId={inst.id} setting={c} sub viewKey={viewKey?.(c)} onReset={k => clearValues(inst.id, k)} />);
  }
  return out;
}

// A ready-made group's setting in the units the same value has on a format 1 panel: a shadow's and a
// backdrop's lengths in em, an animation's times in seconds.
function presetViewKey(g: Group, st: Setting) {
  const name = st.id.slice(g.id.length + 1);
  if (g.preset === 'shadow') return 'p1.s1.' + name;
  if (g.preset === 'backdrop') return 'p1.b.' + name.replace('_', '-');
  if (g.preset === 'animation') return 'p1.enter-' + name;
  return undefined;
}

// A group's settings. A ready-made group shows what means something now: a reflection's values
// once it has an edge, a backdrop's corners, padding and glass for a plate, an animation's length
// while it has an effect, an outline's or a glow's colour and opacity once it has a width.
function groupFields(inst: Instance, g: Group) {
  const list = (inst.settings || []).filter(st => st.groupId === g.id);
  const value = (name: string) => list.find(st => st.id === g.id + '.' + name)?.value;
  const hidden = (st: Setting) => {
    const name = st.id.slice(g.id.length + 1);
    if (g.preset === 'reflection') return name !== 'edge' && value('edge') === 'none';
    if (g.preset === 'backdrop') return value('shape') === 'glow' && ['radius', 'padding_x', 'padding_y', 'blur'].includes(name);
    if (g.preset === 'animation') return name === 'duration' && value('effect') === 'none';
    if (g.preset === 'texteffects') {
      const of = name.startsWith('outline_') ? 'outline' : name.startsWith('glow_') ? 'glow' : '';
      return !!of && !Number(value(of));
    }
    return false;
  };
  return settingFields(inst, list.filter(st => !hidden(st)), st => presetViewKey(g, st));
}

/* --- one component --- */
function InstanceView({ inst }: { inst: Instance }) {
  const sections = useSections('component', ['look', 'content', 'layout', 'parts']);
  // A single panel's own adjustments are on this page, so its row is left out.
  const parts = (inst.parts || []).filter(p => (inst.panels ?? 1) > 1 || p.key.includes('.'));
  // A format 2 component's groups: cards of their own, and rows of the Properties card.
  const cards = (inst.groups || []).filter(g => !g.properties);
  const rows = (inst.groups || []).filter(g => g.properties);
  const valueOf = (key: string) => inst.settings?.find(st => st.id === key)?.value;
  // How it looks first, then what it shows: switches that only show or hide parts of it.
  const own = (inst.settings || []).filter(st => !st.groupId && !st.folded && !st.content);
  const content = (inst.settings || []).filter(st => !st.folded && st.content);
  // Everything the component's reset puts back: its settings, the values its switches turn on and the
  // values its settings stand for, its parts, and values it no longer takes.
  const keys = [
    ...(inst.settings || []).flatMap(st => [st.id, ...(st.strength ? [st.strength.key] : []), ...(st.adjusts ? [st.adjusts] : [])]),
    ...(inst.parts || []).flatMap(p => p.adjustments.map(a => a.key)),
    ...(inst.stale || []),
  ];
  const single = (inst.panels ?? 1) === 1;
  return (
    <>
      <div className="ihead">
        <div className="top">
          <Crumbs label={tr('inspector.crumbs')} items={[{ label: tr('inspector.components'), go: () => select(null) }, { label: inst.label }]} />
          <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" label={tr('theme.more_named', { name: inst.label })} tip={tr('common.more')} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu">
              <MenuList>
                <OrderItems id={inst.id} />
                <MenuDivider />
                <MenuItem disabled={!inst.modified} onClick={() => clearValues(inst.id, keys)}>{tr('inspector.reset_component')}</MenuItem>
                {!inst.base && <MenuItem onClick={() => { select(null); edit('removeInstance', { instance: inst.id }); }}>{tr('inspector.remove')}</MenuItem>}
              </MenuList>
            </MenuPopover>
          </Menu>
        </div>
        <div className="sub">
          <span className="t-cap3 ellipsis">{describe(inst)}</span>
          <label className="showsw">
            {tr('inspector.show')}
            <Switch checked={inst.visible} onChange={on => edit('visible', { instance: inst.id, on })} />
          </label>
        </div>
        {/* What the component keeps for the person is filled in on the Feed page, for every placement of it. */}
        {inst.feed && (
          <div className="sub">
            <button type="button" className="link feedlink" onClick={() => openFeed(inst.ref)}>{tr('feed.edit')}</button>
          </div>
        )}
      </div>
      {inst.missing ? (
        <div className="ibody">
          <div className="notice"><Warning16Regular /><span>{tr('inspector.missing_file')}</span></div>
        </div>
      ) : (
        // What a component looks like and what it shows come first, then its parts one by one; how
        // its lines sit together follows, and where it is (mostly set by dragging it on the stage)
        // and how it comes in are folded until opened. Its opacity as a whole ends the first
        // section, apart from the settings of its own, so that it is not taken for one of them.
        <>
          {(single || own.length > 0) && (
            <Section value="look" title={tr('inspector.look')} sections={sections}>
              <div className="props">
                {single && <PanelField instId={inst.id} pk="p1" attr="size" />}
                {single && <PanelField instId={inst.id} pk="p1" attr="width" />}
                {single && <PanelField instId={inst.id} pk="p1" attr="height" />}
                {settingFields(inst, own)}
                {single && <PanelField instId={inst.id} pk="p1" attr="opacity" label={tr('inspector.component_opacity')} />}
              </div>
            </Section>
          )}
          {content.length > 0 && (
            <Section value="content" title={tr('inspector.content')} sections={sections}>
              <div className="props">
                {content.map(st => <SettingField key={st.id} instId={inst.id} setting={st} onReset={k => clearValues(inst.id, k)} />)}
              </div>
            </Section>
          )}
          {cards.map(g => (
            <Section key={g.id} value={'g:' + g.id} title={g.label} sections={sections}>
              <div className="props">{groupFields(inst, g)}</div>
            </Section>
          ))}
          {parts.length + rows.length > 0 && (
            <Section value="parts" title={tr('inspector.parts')} sections={sections}>
              <div className="list">
                {parts.map(p => {
                  const show = p.adjustments.find(a => a.key === p.key + '.show');
                  return <OpenRow key={p.key} title={p.label} onOpen={() => select(inst.id, p.key)}
                    shown={show?.value !== 'false'} onShow={show && (on => setValue(inst.id, show.key, on ? 'true' : 'false'))} />;
                })}
                {rows.map(g => (
                  <OpenRow key={'g:' + g.id} title={g.label} onOpen={() => select(inst.id, 'g:' + g.id)}
                    shown={!g.toggle || valueOf(g.toggle) === 'on'} onShow={g.toggle ? (on => setValue(inst.id, g.toggle, on ? 'on' : 'off')) : undefined} />
                ))}
              </div>
            </Section>
          )}
          {single && holdsText(inst, 'p1') && (
            <Section value="layout" title={tr('inspector.layout')} sections={sections}>
              <LayoutFields inst={inst} pk="p1" />
            </Section>
          )}
          {single && (
            <Section value="place" title={tr('inspector.place')} sections={sections}>
              <PlaceFields instId={inst.id} pk="p1" />
            </Section>
          )}
          {single && adjustment(inst.id, 'p1.enter') && (
            <Section value="enter" title={tr('inspector.enter')} sections={sections}>
              <EnterFields instId={inst.id} pk="p1" />
            </Section>
          )}
        </>
      )}
    </>
  );
}

/* --- one group of a format 2 component's settings, opened from its Properties card --- */
function GroupView({ inst, id }: { inst: Instance; id: string }) {
  const sections = useSections('group', ['look']);
  const g = inst.groups?.find(x => x.id === id);
  if (!g) return null;
  const keys = (inst.settings || []).filter(st => st.groupId === id).map(st => st.id);
  const crumbs = [{ label: tr('inspector.components'), go: () => select(null) }, { label: inst.label, go: () => select(inst.id) }, { label: g.label }];
  return (
    <>
      <div className="ihead">
        <div className="top"><Crumbs label={tr('inspector.crumbs')} items={crumbs} /></div>
      </div>
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <div className="props">{groupFields(inst, g)}</div>
      </Section>
      <div className="ifoot">
        <Button size="sm" disabled={!g.modified} onClick={() => clearValues(inst.id, keys)}>{tr('inspector.reset_part', { name: g.label })}</Button>
      </div>
    </>
  );
}

/* --- one part: a text, a panel, its shadow or backdrop; or a layer of a scene --- */
function PartView({ inst, partKey }: { inst: Instance | SceneControls; partKey: string }) {
  const kind = /^p\d+\.l\d+\.t\d+$/.test(partKey) ? 'text' : /^p\d+$/.test(partKey) ? 'panel' : 'other';
  const sections = useSections(kind === 'text' ? 'text' : kind === 'panel' ? (inst.id === 'wallpaper' ? 'layer' : 'panel') : 'part',
    kind === 'text' ? ['common'] : ['look', 'layout', 'place']);
  const pt: Part | undefined = inst.parts?.find(p => p.key === partKey);
  if (!pt) return null;
  const attr = (key: string) => key.split('.').pop() || '';
  const field = (a: Part['adjustments'][number]) => <AdjustmentField key={a.key} instId={inst.id} a={a} onReset={() => clearValues(inst.id, [a.key])} />;
  const crumbs = inst.id === 'wallpaper'
    ? [{ label: tr('inspector.wallpaper'), go: () => select(null) }, { label: pt.label }]
    : [{ label: tr('inspector.components'), go: () => select(null) }, { label: inst.label, go: () => select(inst.id) }, { label: pt.label }];
  let body: ReactNode;
  if (kind === 'text') {
    const common = pt.adjustments.filter(a => COMMON_TEXT.includes(attr(a.key)) && a.key.startsWith(pt.key + '.'));
    const more = pt.adjustments.filter(a => !common.includes(a));
    body = (
      <>
        <Section value="common" title={tr('inspector.common')} sections={sections}><div className="props">{common.map(field)}</div></Section>
        {more.length > 0 && <Section value="more" title={tr('common.more')} sections={sections}><div className="props">{more.map(field)}</div></Section>}
      </>
    );
  } else if (kind === 'panel') {
    const look = inst.id === 'wallpaper' ? pt.adjustments.filter(a => ['opacity', 'visible'].includes(attr(a.key))) : [];
    body = (
      <>
        <Section value="look" title={tr('inspector.look')} sections={sections}>
          <div className="props">
            <PanelField instId={inst.id} pk={pt.key} attr="size" />
            <PanelField instId={inst.id} pk={pt.key} attr="width" />
            <PanelField instId={inst.id} pk={pt.key} attr="height" />
            {inst.id !== 'wallpaper' && <PanelField instId={inst.id} pk={pt.key} attr="opacity" />}
            {look.map(field)}
            {inst.id === 'wallpaper' && <PanelField instId={inst.id} pk={pt.key} attr="align" />}
          </div>
        </Section>
        {inst.id !== 'wallpaper' && holdsText(inst as Instance, pt.key) && (
          <Section value="layout" title={tr('inspector.layout')} sections={sections}>
            <LayoutFields inst={inst as Instance} pk={pt.key} />
          </Section>
        )}
        <Section value="place" title={tr('inspector.place')} sections={sections}><PlaceFields instId={inst.id} pk={pt.key} /></Section>
        {inst.id !== 'wallpaper' && adjustment(inst.id, pt.key + '.enter') && (
          <Section value="enter" title={tr('inspector.enter')} sections={sections}><EnterFields instId={inst.id} pk={pt.key} /></Section>
        )}
      </>
    );
  } else {
    const glow = pt.adjustments.find(a => a.key === pt.key + '.shape')?.value === 'glow';
    const shown = pt.adjustments.filter(a => !(glow && PLATE_ONLY.includes(attr(a.key))));
    body = <Section value="look" title={tr('inspector.look')} sections={sections}><div className="props">{shown.map(field)}</div></Section>;
  }
  return (
    <>
      <div className="ihead">
        <div className="top"><Crumbs label={tr('inspector.crumbs')} items={crumbs} /></div>
      </div>
      {body}
      <div className="ifoot">
        <Button size="sm" disabled={!pt.modified} onClick={() => clearValues(inst.id, pt.adjustments.map(a => a.key))}>{tr('inspector.reset_part', { name: pt.label })}</Button>
      </div>
    </>
  );
}

// A part a plugin's program draws (plugin.xml <part>): its size and where it is, as a panel's, until
// moved or sized the program's own choice. Putting it back gives it back to the program.
function PluginPartView({ partKey }: { partKey: string }) {
  const sections = useSections('plugin-part', ['own', 'look', 'place']);
  const draft = useDraft('wallpaper');
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const pt = getState().open?.wallpaper.scene?.parts.find(p => p.key === partKey);
  if (!pt) return null;
  const size = adjustment('wallpaper', partKey + '.size');
  const g = pv.width ? geometry('wallpaper', partKey, 1, { width: pv.width, height: pv.height }, getState().screen) : null;
  // The height it is drawn at while its program places it; none until the program has drawn it.
  const shown = draft?.[partKey + '.size'] ?? (size?.value || (g ? String(roundTo((g.r.height / g.H) * 100, SIZE_STEP)) : ''));
  const keys = ['anchor', 'offset-x', 'offset-y', 'size'].map(k => partKey + '.' + k);
  const write = (v: number | string, gesture?: number) => {
    const set = { [partKey + '.size']: String(v) };
    const values = g ? wholePlacement('wallpaper', partKey, g, set) : set;
    if (gesture) liveSet('wallpaper', values, gesture);
    else setValues('wallpaper', values);
  };
  return (
    <>
      <div className="ihead">
        <div className="top"><Crumbs label={tr('inspector.crumbs')} items={[{ label: tr('inspector.components'), go: () => select(null) }, { label: pt.label }]} /></div>
      </div>
      {(pt.settings?.length ?? 0) > 0 && (
        <Section value="own" title={tr('inspector.part.settings')} sections={sections}>
          <div className="props">
            {pt.settings!.map(st => <SettingField key={st.id} instId="wallpaper" setting={st} onReset={() => clearValues('wallpaper', [st.id])} />)}
          </div>
        </Section>
      )}
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <div className="props">
          {size && shown !== '' && (
            <NumberField id={'part-' + partKey + '-size'} label={size.label} min={size.min} max={size.max} step={size.step} value={shown}
              modified={!pt.auto} view={{ factor: 1, digits: 1, unit: () => tr('unit.screen_height') }} proportional
              write={write} onReset={() => clearValues('wallpaper', keys)} />
          )}
        </div>
        {pt.auto && <p className="inote">{tr('inspector.part.auto.detail')}</p>}
      </Section>
      <Section value="place" title={tr('inspector.place')} sections={sections}><PlaceFields instId="wallpaper" pk={partKey} /></Section>
      <div className="ifoot">
        <Button size="sm" disabled={!pt.modified} onClick={() => clearValues('wallpaper', keys)}>{tr('inspector.reset_part', { name: pt.label })}</Button>
        {pt.removable && (
          <Button size="sm" onClick={() => { select(null); edit('removePart', { instance: partKey }); }}>{tr('inspector.part.remove', { name: pt.label })}</Button>
        )}
      </div>
    </>
  );
}

// One of a panel's own adjustments (its size, how its lines align), showing what a resize on the
// stage is about to set while it is under way. `label` names it where its own name is not enough.
function PanelField({ instId, pk, attr, label }: { instId: string; pk: string; attr: string; label?: string }) {
  const draft = useDraft(instId);
  const a = adjustment(instId, pk + '.' + attr);
  if (!a) return null;
  return <AdjustmentField instId={instId} a={{ ...a, label: label ?? a.label, value: draft?.[a.key] ?? a.value }} onReset={() => clearValues(instId, [a.key])} />;
}

// How a panel's lines sit together, in one place: how they align, whether a text that may hang
// beside the others (an AM/PM marker beside the numbers) is left out of the alignment or counted
// in it, and how far each line is from the one above. Counting the marker in centres the date
// under the whole first line, and the stage's snap lines then take the panel's full width. The
// same values are also on each text's own page.
// Whether a panel's lines hold any text: one that holds only a spectrum has nothing to line up.
const holdsText = (inst: Instance, pk: string) => (inst.parts || []).some(p => p.key.startsWith(pk + '.l') && /\.t\d+$/.test(p.key));

function LayoutFields({ inst, pk }: { inst: Instance; pk: string }) {
  const draft = useDraft(inst.id);
  const rows: { label: string; a: Part['adjustments'][number] }[] = [];
  for (const p of inst.parts || []) {
    if (!p.key.startsWith(pk + '.')) continue;
    for (const a of p.adjustments) {
      if (a.key.endsWith('.hang')) rows.push({ label: p.label, a });
      else if (/\.l\d+\.gap$/.test(a.key)) rows.push({ label: tr('inspector.line_gap_of', { name: p.label }), a });
    }
  }
  const align = adjustment(inst.id, pk + '.align');
  return (
    <div className="props">
      {align && <AdjustmentField instId={inst.id} a={{ ...align, value: draft?.[align.key] ?? align.value }} onReset={() => clearValues(inst.id, [align.key])} />}
      {rows.map(({ label, a }) => (
        <AdjustmentField key={a.key} instId={inst.id} a={{ ...a, label }} onReset={() => clearValues(inst.id, [a.key])} />
      ))}
    </div>
  );
}

// How a panel comes in on the logon screen once the wallpaper is up: its way in, how long it
// waits, how long it takes. The lock-screen preview plays it.
function EnterFields({ instId, pk }: { instId: string; pk: string }) {
  const how = adjustment(instId, pk + '.enter');
  const at = (attr: string) => adjustment(instId, pk + '.' + attr);
  return (
    <div className="props">
      {['enter', 'enter-delay', 'enter-duration'].map(attr => {
        const a = at(attr);
        if (!a || (attr === 'enter-duration' && how?.value === 'none')) return null;
        return <AdjustmentField key={a.key} instId={instId} a={a} onReset={() => clearValues(instId, [a.key])} />;
      })}
    </div>
  );
}

const POSITION_VIEW = (unit: string): View => ({ factor: 1, digits: 1, unit: () => unit });

// Where a panel is: where the middle of its box is, in percent of its display, and for a component's
// panel how far it is turned about that middle (p1.rotate, also set by the knob on the stage; it turns
// about the point its anchor holds, so its offsets follow as the knob's do: offsetsTurnedTo). The
// anchor follows the position, as it does for a drag, and is never shown; lining a panel up with the
// display or with other panels is what the stage's snap lines are for. The margin from the
// display's edges is folded under a link. While the panel is dragged, resized or turned on the stage,
// the fields show where it is going. A position may carry it partly past the display's edges, as long
// as a quarter of its box stays on the display in each direction (geometry.ts, edgeRange).
function PlaceFields({ instId, pk }: { instId: string; pk: string }) {
  const draft = useDraft(instId);
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const [more, setMore] = useState(false);
  const anchor = adjustment(instId, pk + '.anchor'), cur = draft?.[pk + '.anchor'] ?? (anchor ? anchor.value : 'top');
  const modified = ['anchor', 'offset-x', 'offset-y'].some(k => adjustment(instId, pk + '.' + k)?.modified);
  const full = cur === 'full';
  const g = pv.width && !full ? geometry(instId, pk, 1, { width: pv.width, height: pv.height }, getState().screen) : null;
  const c = g ? centreOf(g) : null;
  // A plugin's part: placed whole the first time (geometry.ts wholePlacement), given back whole.
  const plugged = instId === 'wallpaper' && !!instOf(instId)?.parts?.find(p => p.key === pk)?.page;
  const put = (x: number | null, y: number | null, gesture?: number) => {
    if (!g) return;
    const p = placeCentre(g, x, y);
    const values = wholePlacement(instId, pk, g, { [pk + '.anchor']: p.anchor, [pk + '.offset-x']: String(p.ox), [pk + '.offset-y']: String(p.oy) });
    if (gesture) liveSet(instId, values, gesture);
    else setValues(instId, values);
  };
  const reset = () => clearValues(instId, [pk + '.anchor', pk + '.offset-x', pk + '.offset-y', ...(plugged ? [pk + '.size'] : [])]);
  const margin = adjustment(instId, pk + '.margin');
  const turn = instId !== 'wallpaper' ? adjustment(instId, pk + '.rotate') : null;
  const turnTo = (v: number, gesture?: number) => {
    if (!turn) return;
    const values: Record<string, string> = { [turn.key]: String(v) };
    if (g) {
      const o = offsetsTurnedTo(g, v), was = shownOffset(g);
      if (o.ox !== was.ox || o.oy !== was.oy) Object.assign(values, { [pk + '.offset-x']: String(o.ox), [pk + '.offset-y']: String(o.oy) });
    }
    if (gesture) liveSet(instId, values, gesture);
    else setValues(instId, values);
  };
  return (
    <div className="props">
      {instId === 'wallpaper' && !plugged && (
        <ToggleField id={`fill-${pk}`} label={tr('inspector.fill_picture')} value={full}
          write={on => (on ? setValue(instId, pk + '.anchor', 'full') : setValues(instId, { [pk + '.anchor']: 'center', [pk + '.offset-x']: '0', [pk + '.offset-y']: '0' }))} />
      )}
      {c && (
        <>
          <NumberField id={`pos-${instId}-${pk}-x`} label={tr('inspector.x')} detail={tr('inspector.x.detail')} min={c.x0} max={c.x1} step={0.1}
            value={draft?.['#x'] ?? String(clamp(c.x, c.x0, c.x1))} modified={false} view={POSITION_VIEW(tr('unit.screen_width'))}
            write={(v, gesture) => put(v, null, gesture)} onReset={reset} />
          <NumberField id={`pos-${instId}-${pk}-y`} label={tr('inspector.y')} detail={tr('inspector.y.detail')} min={c.y0} max={c.y1} step={0.1}
            value={draft?.['#y'] ?? String(clamp(c.y, c.y0, c.y1))} modified={false} view={POSITION_VIEW(tr('unit.screen_height'))}
            write={(v, gesture) => put(null, v, gesture)} onReset={reset} />
        </>
      )}
      {turn && (
        <NumberField id={`adj-${instId}-${turn.key}`.replace(/\./g, '_')} label={turn.label} detail={turn.detail || undefined} min={turn.min} max={turn.max}
          step={turn.step} value={draft?.[turn.key] ?? turn.value} modified={turn.modified} view={viewFor(turn.key, turn.step)} write={turnTo}
          onReset={() => clearValues(instId, [turn.key])} />
      )}
      {!full && (margin || modified) && (
        <div className="pmore">
          {margin && (
            <button type="button" className="link quietlink" aria-expanded={more} onClick={() => setMore(!more)}>
              {more ? tr('inspector.fewer') : tr('inspector.margin_more')}
            </button>
          )}
          {modified && <button type="button" className="link" onClick={reset}>{tr('inspector.reset_place')}</button>}
        </div>
      )}
      {margin && !full && more && <AdjustmentField instId={instId} a={margin} onReset={() => clearValues(instId, [margin.key])} />}
    </div>
  );
}
