// The theme's sound in the panel beside the stage: its background music and its greeting.
import { useEffect, useRef, useState } from 'react';
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger, Tooltip } from '@fluentui/react-components';
import { Add16Regular, Dismiss16Regular, MusicNote216Regular, Play16Regular, Stop16Regular, Warning16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { greetingUrl, musicUrl, send } from '../native';
import { edit } from '../preview';
import { showSoundSettings, useStore } from '../store';
import type { Greeting, Music, Setting } from '../types';
import { Button, cx, IconButton, ResetButton, Select } from '../ui/controls';
import { NumberField, Prop, ToggleField } from './fields';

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
export function PluginSoundOff({ settings }: { settings: Setting[] }) {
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
export function GreetingView({ g }: { g: Greeting }) {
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
export function MusicView({ m, web }: { m: Music; web: boolean }) {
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
