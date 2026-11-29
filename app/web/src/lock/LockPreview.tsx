// The lock screen as it will behave, full window: the still covers the screen at once, a video
// wallpaper starts over it, and the components come in last. A key or a click "wakes" it: all of
// that fades out over a sketch of the Windows sign-in screen (on a wall of displays, over the main
// display, the others showing what follows the wake there). With `ratio`, it is shown as a display
// of that shape would show it, with black bars around it.
// A plugin's theme is its program's preview (host.cpp PluginFrame): its characters come again over
// the components; woken, it goes on to its sign-in screen over the sketch, clear of the sketch's
// controls, and the pointer over it is the program's; its sound can be turned on.
import { useEffect, useRef, useState, type CSSProperties, type PointerEvent as ReactPointerEvent } from 'react';
import { Speaker216Regular, SpeakerMute16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { SceneFrames, SpectrumFrames, WallpaperVideo } from '../media';
import { calm } from '../motion';
import { lockUrl, ORIGIN } from '../native';
import { motion } from '../preview';
import { setState, shapeOf, themeOf, useStore, wallSlices, type Slice } from '../store';
import { Button, cx } from '../ui/controls';

// What Windows 11 shows once the lock screen has gone, drawn after its own layout at 1920 x 1080
// and scaled with the display (sizes are in cqh of the frame): the wallpaper blurred and darkened
// as Windows does behind the password box, the account picture, the name, the PIN box and its two
// links, and the network, accessibility and power buttons in the corner. It is a sketch: nothing
// in it can be typed into.
// `slice`: on a wall of displays, the main display's part of it, which the sign-in screen fills; the
// still is of the whole wall, and only that part of it shows behind the sketch.
function SignIn({ still, slice }: { still: string; slice?: Slice }) {
  const { env } = useStore();
  return (
    <div className="lock-signin" aria-hidden="true">
      <img className="lock-blur" src={still} alt="" style={slice && { ...within(slice), transformOrigin: `${((slice.x + slice.w / 2) * 100).toFixed(2)}% ${((slice.y + slice.h / 2) * 100).toFixed(2)}%` }} />
      <div className="lock-box">
        {env.accountPicture ? (
          <img className="lock-avatar" src={ORIGIN + 'account'} alt="" />
        ) : (
          <svg className="lock-avatar" viewBox="0 0 100 100">
            <circle cx="50" cy="50" r="50" fill="rgba(255,255,255,.22)" />
            <circle cx="50" cy="39" r="17" fill="#fff" />
            <path d="M18 84c4-17 17-26 32-26s28 9 32 26a50 50 0 0 1-64 0z" fill="#fff" />
          </svg>
        )}
        <div className="lock-name">{env.user || tr('lock.user')}</div>
        <div className="lock-pin"><span>PIN</span></div>
        <div className="lock-link">{tr('lock.forgot_pin')}</div>
        <div className="lock-link">{tr('lock.options')}</div>
      </div>
      <div className="lock-tray">
        <span>{''}</span>
        <span>{''}</span>
        <span>{''}</span>
      </div>
    </div>
  );
}

// A picture of the whole wall placed in one display's part of it so that that part shows: the
// display's box is the slice, the picture is as much larger as the wall is, and moved by where the
// display is on it.
const within = (s: Slice): CSSProperties => ({
  left: `${((-s.x / s.w) * 100).toFixed(3)}%`, top: `${((-s.y / s.h) * 100).toFixed(3)}%`,
  width: `${(100 / s.w).toFixed(3)}%`, height: `${(100 / s.h).toFixed(3)}%`,
});
const box = (s: Slice): CSSProperties => ({
  left: `${(s.x * 100).toFixed(3)}%`, top: `${(s.y * 100).toFixed(3)}%`, width: `${(s.w * 100).toFixed(3)}%`, height: `${(s.h * 100).toFixed(3)}%`,
});

// What a wall of displays shows once woken, as the logon screen leaves it: Windows draws its sign-in
// screen on the main display alone, and each of the others shows what the setting for them says
// (overlay/src/otherdisplays.*): the wallpaper's still blurred and darkened as Windows does behind
// the password box, the still as it is, or nothing. Approximately: the blur here is the browser's.
function AfterWake({ still, slices, others }: { still: string; slices: Slice[]; others: 'blur' | 'picture' | 'black' }) {
  return (
    <>
      {slices.map(s => (
        <div key={s.key} className="lock-screen" style={box(s)}>
          {s.primary ? <SignIn still={still} slice={s} />
            : others !== 'black' && <img className={cx('lock-still', others === 'blur' && 'blurred')} src={still} alt=""
              style={{ ...within(s), transformOrigin: `${((s.x + s.w / 2) * 100).toFixed(2)}% ${((s.y + s.h / 2) * 100).toFixed(2)}%` }} />}
        </div>
      ))}
    </>
  );
}

// One panel of a component on its way in, as the logon screen brings it: its picture alone over
// nothing, where it is (fractions of the frame), and its entrance as the component says.
interface Entering {
  part: string;
  enter: 'fade' | 'rise' | 'zoom' | 'none';
  delay: number;
  duration: number;
  size: number;  // the panel's em, in percent of the display's height
  live: boolean; // it shows what is playing: drawn again every second
  audio: boolean; // it holds a spectrum: drawn moving with the sound (SpectrumFrames), its picture cut to the panel
  theme: string;
  query: string;  // what its pictures were asked for with
  url: string;
  box: number[];
}

type Panel = Omit<Entering, 'url' | 'box' | 'query' | 'theme'>;
const wait = (ms: number) => new Promise(ok => setTimeout(ok, ms));

// Each visible panel's picture and entrance, fetched and decoded before anything comes in, so that
// none of them is late. Null until then. The pictures show the battery and what is playing as
// they are now, as this person's own lock screen would (host.cpp): what is playing is read once
// the preview opens, so the panels wait for it, for at most three seconds. Panels that show what
// is playing are drawn again every second; all are again as the clock turns (the query changes).
// The pictures shown stay until the new ones are decoded, so nothing blinks.
function useEntering(id: string, query: string, wall: boolean) {
  const [parts, setParts] = useState<Entering[] | null>(null);
  const shownFor = useRef(id);
  useEffect(() => {
    let alive = true;
    const urls: string[] = [];
    if (shownFor.current !== id) {
      shownFor.current = id;
      setParts(null);
    }
    const draw = async (e: Panel, q: string): Promise<Entering | null> => {
      try {
        // A panel with a spectrum moves only where the page may move things; otherwise it is one
        // picture like the rest, with the made-up sound previews show. Not on a wall of displays
        // either, where the moving frames would be drawn as on one display the wall's size, out of
        // place: there it is the picture placed on its display, as the theme page shows it.
        const audio = e.audio && motion() && !wall;
        const r = await fetch(audio ? `${ORIGIN}spectrum/${id}/${e.part}.png?${q}&lock=1` : `${ORIGIN}lock/${id}/part/${e.part}.png?${q}`);
        if (!r.ok) return null;
        const url = URL.createObjectURL(await r.blob());
        urls.push(url);
        const img = new Image();
        img.src = url;
        await img.decode();
        return { ...e, audio, theme: id, query: q, url, box: (r.headers.get('X-Part-Box') || '0,0,1,1').split(',').map(Number) };
      } catch {
        return null;  // a panel that cannot be drawn is left out, as the logon screen leaves it out
      }
    };
    (async () => {
      let list: { ready: boolean; parts: Panel[] } = { ready: false, parts: [] };
      for (let tries = 0; alive && tries < 20; ++tries) {
        list = await fetch(`${ORIGIN}lock/${id}/entrance.json?${query}`).then(r => r.json()).catch(() => ({ ready: true, parts: [] }));
        if (list.ready) break;
        await wait(150);
      }
      const out: Entering[] = [];
      for (const e of list.parts) {
        const d = await draw(e, query);
        if (d) out.push(d);
      }
      if (!alive) return;
      setParts(out);
      const live = list.parts.filter(p => p.live && !(p.audio && motion() && !wall));
      for (let n = 1; alive && live.length; ++n) {
        await wait(1000);
        const fresh = new Map<string, Entering>();
        for (const e of live) {
          const d = alive ? await draw(e, `${query}&live=${n}`) : null;
          if (d) fresh.set(e.part, d);
        }
        if (!alive) return;
        setParts(shown => {
          if (!shown) return shown;
          // The pictures replaced are let go a frame after the new ones are in.
          const gone = shown.filter(p => fresh.has(p.part)).map(p => p.url);
          requestAnimationFrame(() => requestAnimationFrame(() => gone.forEach(u => URL.revokeObjectURL(u))));
          return shown.map(p => fresh.get(p.part) ?? p);
        });
      }
    })();
    return () => {
      alive = false;
      urls.forEach(u => URL.revokeObjectURL(u));
    };
  }, [id, query, wall]);
  return parts;
}

// A panel's picture: hidden and, for rise and zoom, set back until `go`; then it comes in after its
// delay, over its duration, as SkinView draws it on the logon screen (opacity eased in and out, the
// motion easing out: 0.35 em up, or from 90 % of its size). When the screen is woken it leaves with
// the rest.
function EnteringPart({ p, go, woke, leave }: { p: Entering; go: boolean; woke: boolean; leave: number }) {
  const still = calm() || p.enter === 'none';
  const away = p.enter === 'rise' ? `translateY(${(0.35 * p.size).toFixed(3)}cqh)` : p.enter === 'zoom' ? 'scale(.9)' : 'none';
  const [x0, y0, x1, y1] = p.box;
  const style: CSSProperties = {
    opacity: go && !woke ? 1 : 0,
    transform: go || still ? 'none' : away,
    transformOrigin: `${(((x0 + x1) / 2) * 100).toFixed(2)}% ${(((y0 + y1) / 2) * 100).toFixed(2)}%`,
    transition: woke
      ? `opacity ${leave}s ease`
      : !go
        ? 'none'
        : still
          ? `opacity 0s linear ${calm() ? 0 : p.delay}s`
          : `opacity ${p.duration}s ease-in-out ${p.delay}s, transform ${p.duration}s cubic-bezier(.33, 1, .68, 1) ${p.delay}s`,
  };
  if (p.audio)
    return (
      <div className="lock-fill" style={style}>
        <SpectrumFrames theme={p.theme} part={p.part} query={`${p.query}&lock=1`} first={{ url: p.url, box: p.box }} />
      </div>
    );
  return <img className="lock-fill" src={p.url} style={style} alt="" />;
}

// A plugin's sound in its preview: off until it is turned on, then as it was left while the app is open.
let soundOn = false;

// Where the sketch's controls are in `frame`, for a plugin's program to keep clear of them as it
// keeps clear of Windows' own (pluginipc.h kMock*, in order: the account picture, the name, the PIN
// box, the links under it, the buttons in the corner), each a little larger than drawn: "x,y,w,h"
// in ten-thousandths of the frame, apart by "_".
function mocks(frame: HTMLElement | null): string {
  const r = frame?.getBoundingClientRect();
  const signIn = frame?.querySelector('.lock-signin');
  if (!r || !r.width || !r.height || !signIn) return '';
  const pad = r.height * 0.006;
  return ['.lock-avatar', '.lock-name', '.lock-pin', '.lock-link', '.lock-tray'].map(sel => {
    const boxes = [...signIn.querySelectorAll(sel)].map(e => e.getBoundingClientRect()).filter(b => b.width && b.height);
    if (!boxes.length) return '0,0,0,0';
    const x0 = Math.min(...boxes.map(b => b.left)) - pad, y0 = Math.min(...boxes.map(b => b.top)) - pad;
    const x1 = Math.max(...boxes.map(b => b.right)) + pad, y1 = Math.max(...boxes.map(b => b.bottom)) + pad;
    const at = (v: number, whole: number) => Math.max(0, Math.min(10000, Math.round((v / whole) * 10000)));
    return [at(x0 - r.left, r.width), at(y0 - r.top, r.height), at(x1 - x0, r.width), at(y1 - y0, r.height)].join(',');
  }).join('_');
}

export function LockPreview({ theme: id, ratio }: { theme: string; ratio?: number }) {
  const s = useStore();
  const root = useRef<HTMLDivElement>(null);
  const frame = useRef<HTMLDivElement>(null);
  const characters = useRef<HTMLCanvasElement>(null);
  const t = themeOf(id);
  const shape = shapeOf(id);
  const w = Math.min(2560, Math.round(screen.width * (window.devicePixelRatio || 1)));
  const aspect = ratio || shape.width / shape.height, h = Math.round(w / aspect);
  // Spanning, the preview is the whole wall (unless shown as one display of another shape).
  const slices = ratio ? [] : wallSlices();
  const query = `w=${w}${ratio ? '&h=' + h : ''}&r=${t?.revision ?? 0}.${s.tick}`;
  const video = !!t && t.wallpaperKind === 'video' && motion();
  const scene = !!t && (t.wallpaperKind === 'scene' || t.wallpaperKind === 'plugin');
  const plugin = !!t && t.wallpaperKind === 'plugin';
  // Its pointer and its sound only where things may move.
  const live = plugin && motion();
  const [started, setStarted] = useState(!(video || scene));
  const [woke, setWoke] = useState(false);
  const [sound, setSound] = useState(soundOn);
  // The pointer over the frame as the program is to be told it, oldest first: "x,y,down" in
  // ten-thousandths of the frame, x -1 outside it. Each frame's request takes one (SceneFrames
  // `query`), so that a press and a release between two frames still both arrive; moves with the
  // button as it was replace the last one waiting.
  const pointer = useRef<string[]>([]);
  const say = (at: string, down: boolean) => {
    if (!live) return;
    const q = pointer.current, said = `${at},${down ? 1 : 0}`;
    if (q.length && q[q.length - 1].endsWith(down ? ',1' : ',0')) q[q.length - 1] = said;
    else q.push(said);
    if (q.length > 32) q.splice(0, q.length - 32);
  };
  const tell = (e: ReactPointerEvent, down: boolean) => {
    const r = frame.current?.getBoundingClientRect();
    if (!r || !r.width || !r.height) return;
    const x = (e.clientX - r.left) / r.width, y = (e.clientY - r.top) / r.height;
    say(x < 0 || y < 0 || x > 1 || y > 1 ? '-1,-1' : `${Math.round(x * 10000)},${Math.round(y * 10000)}`, down);
  };
  const point = () => {
    const p = pointer.current.shift();
    return p ? `&point=${p}` : '';
  };
  const parts = useEntering(id, query, slices.length > 1);
  // As the logon screen does: the components start coming in once the wallpaper is up (moving,
  // for a video or a scene), each after its own delay. A frame later, so that each picture is
  // first drawn where it starts from.
  const [go, setGo] = useState(false);
  useEffect(() => {
    if (!parts || !started || go) return;
    const frame = requestAnimationFrame(() => requestAnimationFrame(() => setGo(true)));
    return () => cancelAnimationFrame(frame);
  }, [parts, started, go]);
  const close = () => setState({ lock: null });

  useEffect(() => {
    root.current?.focus();
    if (!calm()) root.current?.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 150, easing: 'linear' });
    const key = (e: KeyboardEvent) => {
      e.stopPropagation();
      e.preventDefault();
      if (e.key === 'Escape') close();
      else setWoke(true);
    };
    document.addEventListener('keydown', key, true);
    return () => document.removeEventListener('keydown', key, true);
  }, []);

  if (!t) return null;
  const fade = (on: boolean, seconds: number): CSSProperties => ({ opacity: on ? 1 : 0, transition: calm() ? 'none' : `opacity ${seconds}s ease` });
  // Woken, everything over the sign-in screen leaves together as the theme's wake transition says,
  // the way the logon screen moves its windows: fading, growing as it fades, sliding up, or at once.
  const wake = calm() ? 'cut' : t.wake, leave = wake === 'cut' ? 0 : t.wakeSeconds;
  const leaving: CSSProperties = !woke
    ? {}
    : wake === 'slide'
      ? { transform: 'translateY(-100%)', transition: `transform ${leave}s ease-in-out` }
      : wake === 'zoom'
        ? { transform: 'scale(1.08)', opacity: 0, transition: `transform ${leave}s cubic-bezier(.33, 1, .68, 1), opacity ${leave}s ease-in-out` }
        : { opacity: 0, transition: wake === 'cut' ? 'none' : `opacity ${leave}s linear` };
  return (
    // The press that wakes it is not the program's; once woken, every press is, as on the logon screen.
    // Nothing in it is dragged away as a picture: a drag over its images would otherwise end the
    // pointer's events (a headpat is a drag).
    <div ref={root} className="lock" role="dialog" aria-label={tr('lock.label')} tabIndex={-1}
      onPointerDown={e => { if (woke) tell(e, true); setWoke(true); }}
      onPointerMove={e => tell(e, woke && e.buttons !== 0)} onPointerUp={e => tell(e, false)}
      onPointerCancel={e => tell(e, false)} onPointerLeave={() => say('-1,-1', false)} onDragStart={e => e.preventDefault()}>
      <div ref={frame} className="lock-frame" style={{ width: `min(100vw, ${(100 * aspect).toFixed(2)}vh)`, height: `min(100vh, ${(100 / aspect).toFixed(2)}vw)` }}>
        {slices.length > 1 ? <AfterWake still={lockUrl(id, 'still', query)} slices={slices} others={s.lib?.settings.otherDisplays ?? 'blur'} />
          : <SignIn still={lockUrl(id, 'still', query)} />}
        {/* A plugin's program, woken: its sign-in screen over the sketch, as it draws over Windows'
            own once it takes the screen over, under what the lock screen leaves behind. The same
            program as the lock screen's frames, which stop where they were. */}
        {plugin && woke && (
          <SceneFrames theme={id} width={w} height={ratio ? h : 0} moving={motion()} lock audio={sound} still={false}
            query={() => `&phase=credential&mock=${mocks(frame.current)}${point()}`} />
        )}

        <div className="lock-fill" style={leaving}>
          <img className="lock-fill" src={lockUrl(id, 'still', query)} alt="" />
          {video && (
            <WallpaperVideo wallpaper={t.wallpaperRef} fit={t.fit} focus={t.focus} brightness={t.brightness} blur={t.blur} crossfade={t.crossfade} fade={false} onPlaying={() => setStarted(true)}
              style={fade(started, 0)} slices={slices} />
          )}
          {scene && (
            <SceneFrames theme={id} width={w} height={ratio ? h : 0} moving={motion() && !t.sceneStatic} onFrame={() => setStarted(true)}
              style={fade(started, 0)} lock={plugin} audio={sound} paused={plugin && woke} front={plugin ? characters : undefined}
              query={plugin ? point : undefined} />
          )}
          {parts?.map(p => <EnteringPart key={p.part} p={p} go={go} woke={false} leave={0} />)}
          {plugin && <canvas ref={characters} className="lock-characters" style={fade(started, 0)} />}
        </div>
      </div>
      <div className="lock-hint">{woke ? tr('lock.hint.awake') : tr('lock.hint.wake')}</div>
      <div className="lock-actions">
        {/* Turning it on or off starts the program again: it can only be asked for at its start. */}
        {live && (
          <Button size="sm" icon={sound ? <Speaker216Regular /> : <SpeakerMute16Regular />} aria-pressed={sound}
            onPointerDown={e => e.stopPropagation()} onClick={() => { soundOn = !sound; setSound(soundOn); }}>
            {tr(sound ? 'lock.sound.off' : 'lock.sound.on')}
          </Button>
        )}
        <Button size="sm" className="lock-exit" onPointerDown={e => e.stopPropagation()} onClick={close}>{tr('lock.exit')}</Button>
      </div>
    </div>
  );
}
