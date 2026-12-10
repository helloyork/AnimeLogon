// The lock screen as it will behave, full window: the still covers the screen at once, a video
// wallpaper starts over it, and the components come in last. A key or a click "wakes" it: all of
// that fades out over a sketch of the Windows sign-in screen (on a wall of displays, over the main
// display, the others showing what follows the wake there). With `ratio`, it is shown as a display
// of that shape would show it, with black bars around it.
// A plugin's theme is its program's preview (host.cpp PluginFrame): its characters come again over
// the components; woken, it goes on to its sign-in screen over the sketch, clear of the sketch's
// controls, and the pointer over it is the program's; its sound can be turned on.
// Before it is woken, the components that take input work as on the lock screen (app/src/locksession.h):
// once they are in, each is shown live, its buttons pressed, hovered and dragged with the lock screen's
// own rules, and only a press nothing takes -- or a key no component takes -- wakes it. What they ask
// of the machine is only shown: a slider moves, another theme is shown for theme.next; nothing
// reaches the machine.
import { Fragment, useEffect, useRef, useState, type CSSProperties, type PointerEvent as ReactPointerEvent } from 'react';
import { Speaker216Regular, SpeakerMute16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { blendOf, type Blend } from '../blend';
import { Covered, holdCover } from '../covers';
import { glassOf, GlassLayer, type PictureGlass } from '../glass';
import { MOST_PIECES, MovingFrames, SceneFrames, ScenePiece, usePieceSlots, WallpaperVideo } from '../media';
import { calm } from '../motion';
import { fetchBody, listen, lockUrl, musicUrl, ORIGIN, send } from '../native';
import { motion } from '../preview';
import { fitted } from '../ratio';
import { setState, shapeOf, themeOf, useStore, wallSlices, type Slice } from '../store';
import { Button, cx } from '../ui/controls';

// What an input came to (host.cpp LockInput), by the number it was sent with.
interface Answer { wake: boolean; took: boolean; theme: string }
let asked = 0;
const answers = new Map<number, (a: Answer) => void>();
listen(m => {
  if (m.type === 'yield') {
    yieldingNow = m.on;
    yielding.forEach(f => f(m.on));
  }
  if (m.type === 'musicNext') drawnMusic.get(m.theme)?.(m.file);
  if (m.type !== 'lockInput') return;
  answers.get(m.seq)?.(m);
  answers.delete(m.seq);
});
// Whoever plays the preview's music, or says why the preview is silent, told when its sound -- the
// music, a web wallpaper's page, a plugin's program -- gives way to another program's sound and when
// it comes back (host.cpp, previewyield.h), as the logon screen's sound does.
const yielding = new Set<(on: boolean) => void>();
let yieldingNow = false;
// Whoever plays a theme's music files one after another, told each next one as the program draws it
// (host.cpp NextPreviewMusic), by theme.
const drawnMusic = new Map<string, (file: string) => void>();
function lockInput(args: Record<string, unknown>): Promise<Answer> {
  const seq = ++asked;
  return new Promise(ok => {
    answers.set(seq, ok);
    send('lockInput', { seq, ...args });
  });
}
// The picture at `url`, fetched once as long as it is asked for, for each place that shows it (the still
// shows in two or three), and through shared memory (native.ts fetchBody): it is as large as the display.
// The one before stays until it has come; the URL itself if it could not be fetched so.
export function useFetched(url: string): string {
  const [got, setGot] = useState<{ url: string; object: string }>({ url: '', object: '' });
  const kept = useRef('');
  useEffect(() => {
    let alive = true;
    void fetchBody(url).then(blob => {
      if (!alive) return;
      const object = blob ? URL.createObjectURL(blob) : '';
      if (kept.current) URL.revokeObjectURL(kept.current);
      kept.current = object;
      setGot({ url, object });
    });
    return () => { alive = false; };
  }, [url]);
  useEffect(() => () => {
    if (kept.current) URL.revokeObjectURL(kept.current);
    kept.current = '';
  }, []);
  return got.object || got.url;
}

// When the person last moved or pressed over the preview: the live components are asked for often
// for a while after, so that what the pointer does shows at once.
let lastInput = 0;

// What Windows 11 shows once the lock screen has gone, drawn after its own layout at 1920 x 1080
// and scaled with the display (sizes are in cqh of the frame): the wallpaper blurred and darkened
// as Windows does behind the password box, the account picture, the name, the PIN box and its two
// links, and the network, accessibility and power buttons in the corner. It is a sketch: nothing
// in it can be typed into.
// `slice`: on a wall of displays, the main display's part of it, which the sign-in screen fills; the
// still is of the whole wall, and only that part of it shows behind the sketch.
// Also the theme page's stage, on a plugin's theme's sign-in page (editor/Canvas.tsx).
export function SignIn({ still, slice }: { still: string; slice?: Slice }) {
  const { env } = useStore();
  return (
    <div className="lock-signin" aria-hidden="true">
      <img className="lock-blur" src={still || undefined} alt="" style={slice && { ...within(slice), transformOrigin: `${((slice.x + slice.w / 2) * 100).toFixed(2)}% ${((slice.y + slice.h / 2) * 100).toFixed(2)}%` }} />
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
            : others !== 'black' && <img className={cx('lock-still', others === 'blur' && 'blurred')} src={still || undefined} alt=""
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
  audio: boolean; // it holds a spectrum, which moves with the sound
  moving: boolean; // it moves on its own: a CSS animation, words scrolling round
  framed: boolean; // it is drawn from frames (MovingFrames), as it holds a spectrum or moves, and the page may move things
  instance: string;  // the placement it is a panel of
  takes: boolean;    // its component takes input: shown live once in (LiveComponent)
  cover?: string;    // where what covers it is served, when a layer of the theme is over it (covers.tsx)
  level?: number;    // how many pieces of the wallpaper lie under it (media.tsx ScenePiece)
  theme: string;
  query: string;  // what its pictures were asked for with
  url: string;
  box: number[];
  glass: PictureGlass | null;  // its glass, which the page draws under it (glass.tsx)
  blend?: Blend;  // what it is blended with the wallpaper by (blend.ts)
}

type Panel = Omit<Entering, 'url' | 'box' | 'query' | 'theme' | 'glass' | 'blend' | 'framed'>;
const wait = (ms: number) => new Promise(ok => setTimeout(ok, ms));

// Each visible panel's picture and entrance, fetched and decoded before anything comes in, so that
// none of them is late. Null until then. The pictures show the battery and what is playing as
// they are now, as this person's own lock screen would (host.cpp): what is playing is read once
// the preview opens, so the panels wait for it, for at most three seconds. Panels that show what
// is playing are drawn again every second; all are again as the clock turns (the query changes).
// The pictures shown stay until the new ones are decoded, so nothing blinks. `pieces`: how many the
// wallpaper has for panels to lie between (media.tsx ScenePiece).
function useEntering(id: string, query: string, wall: boolean) {
  const [parts, setParts] = useState<Entering[] | null>(null);
  const [pieces, setPieces] = useState(0);
  const shownFor = useRef(id);
  useEffect(() => {
    let alive = true;
    const urls: string[] = [];
    // What covers them, ready before they come in: what is put up later would miss the start of it.
    const covers = new Map<string, ReturnType<typeof holdCover>>();
    if (shownFor.current !== id) {
      shownFor.current = id;
      setParts(null);
    }
    const draw = async (e: Panel, q: string): Promise<Entering | null> => {
      try {
        // A panel with a spectrum, or one that moves on its own, moves only where the page may move
        // things; otherwise it is one picture like the rest, with the made-up sound previews show, or
        // stopped where this moment has it. Not on a wall of displays either, where the moving frames
        // would be drawn as on one display the wall's size, out of place: there it is the picture
        // placed on its display, as the theme page shows it. Its first frame is drawn afresh.
        const framed = (e.audio || e.moving) && motion() && !wall;
        const r = await fetch(framed ? `${ORIGIN}moving/${id}/${e.part}.bmp?${q}&lock=1&fresh=1` : `${ORIGIN}lock/${id}/part/${e.part}.png?${q}`);
        if (!r.ok) return null;
        const url = URL.createObjectURL(await r.blob());
        urls.push(url);
        const img = new Image();
        img.src = url;
        await img.decode();
        if (e.cover && alive) {
          if (!covers.has(e.cover)) covers.set(e.cover, holdCover(e.cover));
          await covers.get(e.cover)!.ready;
        }
        return { ...e, framed, theme: id, query: q, url, box: (r.headers.get('X-Part-Box') || '0,0,1,1').split(',').map(Number), glass: glassOf(r), blend: blendOf(r) };
      } catch {
        return null;  // a panel that cannot be drawn is left out, as the logon screen leaves it out
      }
    };
    (async () => {
      let list: { ready: boolean; parts: Panel[]; pieces?: number } = { ready: false, parts: [] };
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
      setPieces(list.pieces ?? 0);
      setParts(out);
      const live = list.parts.filter(p => p.live && !((p.audio || p.moving) && motion() && !wall));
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
      covers.forEach(c => c.letGo());
    };
  }, [id, query, wall]);
  return { parts, pieces };
}

// A panel's picture: hidden and, for rise and zoom, set back until `go`; then it comes in after its
// delay, over its duration, as SkinView draws it on the logon screen (opacity eased in and out, the
// motion easing out: 0.35 em up, or from 90 % of its size). When the screen is woken it leaves with
// the rest. `gone`: its component is shown live in its place (LiveComponent), and it is not drawn.
function EnteringPart({ p, go, woke, leave, gone }: { p: Entering; go: boolean; woke: boolean; leave: number; gone?: boolean }) {
  const still = calm() || p.enter === 'none';
  const away = p.enter === 'rise' ? `translateY(${(0.35 * p.size).toFixed(3)}cqh)` : p.enter === 'zoom' ? 'scale(.9)' : 'none';
  const [x0, y0, x1, y1] = p.box;
  if (gone) return null;
  const style: CSSProperties = {
    mixBlendMode: p.blend,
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
  // Its glass under it, coming in and leaving with it: moved by a layer of its own and faded piece by
  // piece, as a faded layer would see nothing under it (glass.tsx).
  // What covers it stays where it is as it comes in: the glass's goes back by as much.
  const h = p.glass?.height ?? 0, w = p.glass?.width ?? 0;
  const back: CSSProperties = {
    transform: style.transform === 'none' ? 'none' : p.enter === 'rise' ? `translateY(${(-0.0035 * p.size * h).toFixed(3)}px)` : `scale(${1 / 0.9})`,
    transformOrigin: `${(((x0 + x1) / 2) * w).toFixed(2)}px ${(((y0 + y1) / 2) * h).toFixed(2)}px`,
    transition: style.transition,
  };
  const glass = p.glass && (
    <GlassLayer glass={p.glass.glass} width={p.glass.width} height={p.glass.height} covers={p.cover ? { [p.instance]: p.cover } : undefined} back={back}
      style={{ transform: style.transform, transformOrigin: style.transformOrigin, transition: style.transition }}
      fade={{ shown: Number(style.opacity), transition: style.transition }} />
  );
  if (p.framed)
    return (
      <>
        {glass}
        <Covered by={p.cover} blend={p.blend}>
          <div className="lock-fill" style={style}>
            <MovingFrames theme={p.theme} part={p.part} query={`${p.query}&lock=1`} first={{ url: p.url, box: p.box }} glass={false} />
          </div>
        </Covered>
      </>
    );
  return (
    <>
      {glass}
      <Covered by={p.cover} blend={p.blend}><img className="lock-fill" src={p.url} style={style} alt="" /></Covered>
    </>
  );
}

// What a component's long press did, as a live frame's response says it (host.cpp lock/<theme>/live/).
function answerOf(r: Response): Answer | null {
  const wake = r.headers.get('X-Live-Wake') === '1';
  const theme = r.headers.get('X-Live-Theme') || '';
  return wake || theme ? { wake, took: false, theme } : null;
}

// A component that takes input, live: the native side draws it as it is each moment, with the pointer
// over it as the person has it (app/src/locksession.h), cut to what it touches, and this lays each
// picture where it is over the frame. It is asked for once a step of the components' frame rate cap
// while it moves on its own (X-Live-Next, at most about sixty times a second), about sixty times a
// second while the person has just moved or pressed, and four times a second otherwise (a clock, what
// plays); the answer is empty while nothing has changed. `onShown` once its first picture is up, for
// its panels' still pictures to give way; `onAnswer` with what a long press did.
function LiveComponent({ theme, instance, query, active, cover, onShown, onAnswer }: {
  theme: string; instance: string; query: string; active: boolean; cover?: string;
  onShown: (instance: string) => void; onAnswer: (a: Answer) => void;
}) {
  const img = useRef<HTMLImageElement>(null);
  const callbacks = useRef({ active, onShown, onAnswer });
  callbacks.current = { active, onShown, onAnswer };
  // Its glass, which the page draws under it (glass.tsx), as the last picture's response said it.
  const [glass, setGlass] = useState<PictureGlass | null>(null);
  const [blend, setBlend] = useState<Blend>();
  useEffect(() => {
    let alive = true, timer = 0, url = '', fails = 0, shown = false, placed = '', glassSaid = '';
    const next = async () => {
      if (!alive) return;
      if (document.hidden || !callbacks.current.active) {
        timer = window.setTimeout(next, 500);
        return;
      }
      const started = performance.now();
      let moving = false, step = 16;
      try {
        const r = await fetch(`${ORIGIN}lock/${theme}/live/${instance}.bmp?${query}`, { cache: 'no-store' });
        if (!alive) return;
        moving = r.headers.get('X-Live-Moving') === '1';
        const said = Number(r.headers.get('X-Live-Next'));
        if (moving && r.headers.has('X-Live-Next') && Number.isFinite(said)) step = Math.max(16, said);
        const a = answerOf(r);
        if (a) callbacks.current.onAnswer(a);
        if (r.status === 200) {
          const fresh = URL.createObjectURL(await r.blob());
          const picture = new Image();
          picture.src = fresh;
          await picture.decode().catch(() => {});
          if (!alive) return URL.revokeObjectURL(fresh);
          const el = img.current, box = r.headers.get('X-Part-Box') || '0,0,0,0';
          if (el) {
            // Where it goes and what it shows change together, in the same paint.
            if (box !== placed) {
              placed = box;
              const [x0, y0, x1, y1] = box.split(',').map(Number);
              Object.assign(el.style, { left: `${x0 * 100}%`, top: `${y0 * 100}%`, width: `${(x1 - x0) * 100}%`, height: `${(y1 - y0) * 100}%` });
              el.style.display = x1 > x0 && y1 > y0 ? 'block' : 'none';
            }
            el.src = fresh;
          }
          const said = r.headers.get('X-Part-Glass') || '';
          if (said !== glassSaid) {
            glassSaid = said;
            setGlass(glassOf(r));
          }
          setBlend(blendOf(r));
          const old = url;
          url = fresh;
          if (old) requestAnimationFrame(() => URL.revokeObjectURL(old));
          if (!shown) {
            shown = true;
            callbacks.current.onShown(instance);
          }
          fails = 0;
        } else if (r.status !== 204) ++fails;
      } catch {
        ++fails;
      }
      const touched = performance.now() - lastInput < 1500;
      const every = touched ? 16 : moving ? step : 250;
      if (alive && fails < 40) timer = window.setTimeout(next, fails ? 500 : Math.max(0, every - (performance.now() - started)));
    };
    timer = window.setTimeout(next, 0);
    return () => {
      alive = false;
      clearTimeout(timer);
      if (url) URL.revokeObjectURL(url);
    };
  }, [theme, instance, query]);
  return (
    <>
      {glass && <GlassLayer glass={glass.glass} width={glass.width} height={glass.height} covers={cover ? { [instance]: cover } : undefined} />}
      <Covered by={cover} blend={blend}><img ref={img} className="lock-live" style={{ mixBlendMode: blend }} alt="" draggable={false} /></Covered>
    </>
  );
}

// The preview's sound -- a plugin's or a web wallpaper's own, the theme's music -- as the settings' Play
// sound says, as on the logon screen, until it is turned on or off here; then as it was left while the
// app is open. Without sound the plugin still talks, with its subtitles, only nothing is heard.
let soundChosen: boolean | null = null;

// Where the sketch's controls are in `frame`, for a plugin's program to keep clear of them as it
// keeps clear of Windows' own (pluginipc.h kMock*, in order: the account picture, the name, the PIN
// box, the links under it, the buttons in the corner), each a little larger than drawn: "x,y,w,h"
// in ten-thousandths of the frame, apart by "_".
export function mocks(frame: HTMLElement | null): string {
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
  const dpr = window.devicePixelRatio || 1, aspect = ratio || shape.width / shape.height;
  const [w, h] = fitted(aspect, screen.width * dpr, ratio ? screen.height * dpr : Infinity);
  // Spanning, the preview is the whole wall (unless shown as one display of another shape).
  const slices = ratio ? [] : wallSlices();
  const query = `w=${w}${ratio ? '&h=' + h : ''}&r=${t?.revision ?? 0}.${s.tick}`;
  const still = useFetched(lockUrl(id, 'still', query));
  const video = !!t && t.wallpaperKind === 'video' && motion();
  const web = !!t && t.wallpaperKind === 'web';
  // The open project's picture, once it is animated, is drawn as it is now; the stage's frames wait meanwhile.
  const scene = !!t && (t.wallpaperKind === 'scene' || t.wallpaperKind === 'plugin' || web || (s.project?.id === id && !!s.project.scene));
  const plugin = !!t && t.wallpaperKind === 'plugin';
  // Its pointer and its sound only where things may move; a web wallpaper's page has the pointer while
  // the lock screen's content takes input.
  const live = (plugin || (web && !!s.lib?.settings.componentInput)) && motion();
  // A web wallpaper's page plays its sound wherever it moves, whether or not it has the pointer.
  const hears = (plugin && live) || (web && motion());
  // A web wallpaper whose theme lets it take clicks, while the lock screen's content takes input at
  // all: a press no component takes goes to its page where the page takes clicks (`regions`, in
  // fractions of the frame; none: anywhere), and does not wake it. Touch and a pen near the bottom
  // still wake it, as their swipe up does on the logon screen. `pageHas` while the page has a press.
  const takesClicks = web && !!t?.interactive && !!s.lib?.settings.componentInput;
  const regions = useRef<number[][]>([]);
  const pageHas = useRef(false);
  const [started, setStarted] = useState(!(video || scene));
  const [woke, setWoke] = useState(false);
  // A plugin's program, woken, draws the sign-in screen from its next frames on. Until the first of
  // them is up, the lock screen stays as it was, as the logon screen keeps its own windows until the
  // program says it has taken the screen over (overlay.cpp holdFade): giving way at once showed the
  // bare sketch for a moment before the program's wake played over it. After as long as the logon
  // screen waits (plugins.h kHandoverMs), it gives way all the same.
  const [handed, setHanded] = useState(false);
  useEffect(() => {
    if (!plugin || !woke || handed) return;
    const timer = window.setTimeout(() => setHanded(true), 1500);
    return () => clearTimeout(timer);
  }, [plugin, woke, handed]);
  const leaves = woke && (!plugin || handed);
  const [sound, setSound] = useState(soundChosen ?? !!s.lib?.settings.audio.enabled);
  // Silent for now while another program makes sound (settings: Mute while other audio plays): said
  // beside the sound switch, so that the preview does not look as if it had no sound at all.
  const [givesWay, setGivesWay] = useState(yieldingNow);
  useEffect(() => {
    yielding.add(setGivesWay);
    return () => { yielding.delete(setGivesWay); };
  }, []);
  // The theme's music, as the logon screen plays it: a music file that loops, music files one after
  // another, each next one drawn by the program ("draw:<file>,<file>..."), or a video wallpaper's sound
  // track (a page's and a plugin's sound come through them), at its volume under the settings' volumes,
  // while the preview's sound is on. It goes on over the sign-in screen, as the logon screen's does.
  const music = motion() && t?.music ? t.music : '';
  const gain = Math.min(1, Math.max(0, t?.musicGain ?? 0));
  // While another program makes sound it is silent, as the logon screen's is with the setting on:
  // down over half a second, back over a second and a half.
  useEffect(() => {
    if (!music || !sound || !gain) return;
    const drawn = music.startsWith('draw:');
    let el: HTMLAudioElement | null = null;
    let level = 1, target = 1, timer = 0;
    const play = (what: string) => {
      el?.pause();
      el?.removeAttribute('src');
      const next = new Audio(musicUrl(id, what));
      next.loop = !drawn;
      next.volume = gain * level;
      // Each file once; then the next one, as the program draws it.
      if (drawn) next.onended = () => send('musicNext', { theme: id });
      void next.play().catch(() => {});
      el = next;
    };
    const step = () => {
      level = target < level ? Math.max(target, level - 0.05 / 0.5) : Math.min(target, level + 0.05 / 1.5);
      if (el) el.volume = gain * level;
      timer = level === target ? 0 : window.setTimeout(step, 50);
    };
    const yieldTo = (on: boolean) => {
      target = on ? 0 : 1;
      if (!timer) step();
    };
    yielding.add(yieldTo);
    send('previewMusic', { on: true });
    if (drawn) {
      drawnMusic.set(id, play);
      send('musicNext', { theme: id });
    } else {
      play(music);
    }
    return () => {
      yielding.delete(yieldTo);
      if (drawnMusic.get(id) === play) drawnMusic.delete(id);
      if (timer) clearTimeout(timer);
      send('previewMusic', { on: false });
      el?.pause();
      el?.removeAttribute('src');
    };
  }, [id, music, sound, gain]);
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
  // What a web wallpaper's frames ask with: the pointer, while the page has it, and once woken that it
  // is, for its sound to stop as the logon screen's fades out over the wake.
  const webQuery = () => (live ? point() : '') + (state.current.woke ? '&woke=1' : '');
  const forPage = (e: ReactPointerEvent) => {
    if (!takesClicks || e.button !== 0 || !e.isPrimary) return false;
    const r = frame.current?.getBoundingClientRect();
    if (!r || !r.width || !r.height) return false;
    const x = (e.clientX - r.left) / r.width, y = (e.clientY - r.top) / r.height;
    if (x < 0 || y < 0 || x > 1 || y > 1 || (e.pointerType !== 'mouse' && y > 0.9)) return false;
    return !regions.current.length || regions.current.some(([x0, y0, x1, y1]) => x >= x0 && x < x1 && y >= y0 && y < y1);
  };
  const toPage = (e: ReactPointerEvent) => {
    pageHas.current = true;
    tell(e, true);
  };
  const { parts, pieces } = useEntering(id, query, slices.length > 1);
  // A picture in pieces is up with the frame they come in.
  const slots = usePieceSlots();
  const [framed, setFramed] = useState(false);
  const up = started && (!pieces || framed);
  // As the logon screen does: the components start coming in once the wallpaper is up (moving,
  // for a video or a scene), each after its own delay. A frame later, so that each picture is
  // first drawn where it starts from.
  const [go, setGo] = useState(false);
  useEffect(() => {
    if (!parts || !up || go) return;
    const frame = requestAnimationFrame(() => requestAnimationFrame(() => setGo(true)));
    return () => cancelAnimationFrame(frame);
  }, [parts, up, go]);
  const close = () => setState({ lock: null });

  // The components that take input (none when the settings say components take none), and the
  // session the native side keeps for them: the size and the theme's revision, not the clock's tick,
  // so that what is hovered or on which page stays as the minutes turn.
  const takers = s.lib?.settings.componentInput ? [...new Set((parts ?? []).filter(p => p.takes).map(p => p.instance))] : [];
  const input = takers.length > 0;
  const liveQuery = `w=${w}${ratio ? '&h=' + h : ''}&r=${t?.revision ?? 0}`;
  // Once every panel is in, each of them is shown live; until its first live picture is up, its panels' own.
  const [settled, setSettled] = useState(false);
  const [shownLive, setShownLive] = useState<string[]>([]);
  useEffect(() => {
    if (!go || !parts || settled) return;
    const last = calm() ? 0 : Math.max(0, ...parts.map(p => p.enter === 'none' ? p.delay : p.delay + p.duration));
    const timer = window.setTimeout(() => setSettled(true), last * 1000 + 50);
    return () => clearTimeout(timer);
  }, [go, parts, settled]);
  const state = useRef({ woke, input, liveQuery });
  state.current = { woke, input, liveQuery };
  const answer = (a: Answer) => {
    if (state.current.woke) return;
    if (a.theme) setState({ lock: { theme: a.theme, ratio } });
    else if (a.wake) setWoke(true);
  };
  const where = (e: { clientX: number; clientY: number }) => {
    const r = frame.current?.getBoundingClientRect();
    return r && r.width && r.height ? { x: (e.clientX - r.left) / r.width, y: (e.clientY - r.top) / r.height } : { x: -1, y: -1 };
  };
  const deviceOf = (e: ReactPointerEvent) => e.pointerType === 'pen' ? 'pen' : e.pointerType === 'touch' ? 'touch' : 'mouse';
  const inputs = (kind: string, args: Record<string, unknown>) => lockInput({ theme: id, query: state.current.liveQuery, kind, ...args });
  // Moves go once a frame, the newest.
  const moved = useRef<{ x: number; y: number; device: string } | null>(null);
  const moving = useRef(0);
  const sendMove = () => {
    moving.current = 0;
    const m = moved.current;
    moved.current = null;
    if (m && !state.current.woke) void inputs('move', m).then(answer);
  };
  const wakeNow = () => {
    if (state.current.input) void inputs('cancel', {});
    setWoke(true);
  };

  useEffect(() => {
    root.current?.focus();
    if (!calm()) root.current?.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 150, easing: 'linear' });
    const key = (e: KeyboardEvent) => {
      e.stopPropagation();
      e.preventDefault();
      if (e.key === 'Escape') return close();
      if (e.repeat) return;  // a key held down is one press
      if (!state.current.input || state.current.woke) return setWoke(true);
      // One key press a time the screen comes up may go to a component that takes it.
      lastInput = performance.now();
      void inputs('key', { vk: e.keyCode }).then(answer);
    };
    document.addEventListener('keydown', key, true);
    return () => {
      document.removeEventListener('keydown', key, true);
      cancelAnimationFrame(moving.current);
      send('lockEnd');
    };
  }, []);

  if (!t) return null;
  const fade = (on: boolean, seconds: number): CSSProperties => ({ opacity: on ? 1 : 0, transition: calm() ? 'none' : `opacity ${seconds}s ease` });
  // Woken, everything over the sign-in screen leaves together as the theme's wake transition says,
  // the way the logon screen moves its windows: fading, growing as it fades, sliding up, or at once.
  const wake = calm() ? 'cut' : t.wake, leave = wake === 'cut' ? 0 : t.wakeSeconds;
  const leaving: CSSProperties = !leaves
    ? {}
    : wake === 'slide'
      ? { transform: 'translateY(-100%)', transition: `transform ${leave}s ease-in-out` }
      : wake === 'zoom'
        ? { transform: 'scale(1.08)', opacity: 0, transition: `transform ${leave}s cubic-bezier(.33, 1, .68, 1), opacity ${leave}s ease-in-out` }
        : { opacity: 0, transition: wake === 'cut' ? 'none' : `opacity ${leave}s linear` };
  return (
    // The press that wakes it is not the program's; once woken, every press is, as on the logon screen.
    // Before that, a press goes to the components that take input, which say whether it wakes the
    // screen: the primary button, a pen or a finger; any other button, or a second finger, wakes it.
    // Nothing in it is dragged away as a picture: a drag over its images would otherwise end the
    // pointer's events (a headpat is a drag).
    <div ref={root} className={cx('lock', input && !woke && 'lock-input')} role="dialog" aria-label={tr('lock.label')} tabIndex={-1}
      onPointerDown={e => {
        if (woke) return tell(e, true);
        const page = forPage(e);
        if (!input || e.button !== 0 || !e.isPrimary) return page ? toPage(e) : wakeNow();
        lastInput = performance.now();
        root.current?.setPointerCapture?.(e.pointerId);  // a slider dragged off the frame goes on
        void inputs('down', { ...where(e), device: deviceOf(e) }).then(a => (a.wake && page && !state.current.woke ? toPage(e) : answer(a)));
      }}
      onPointerMove={e => {
        tell(e, (woke || pageHas.current) && e.buttons !== 0);
        if (!input || woke || !e.isPrimary) return;
        lastInput = performance.now();
        moved.current = { ...where(e), device: deviceOf(e) };
        if (!moving.current) moving.current = requestAnimationFrame(sendMove);
      }}
      onPointerUp={e => {
        tell(e, false);
        pageHas.current = false;
        if (!input || woke || !e.isPrimary) return;
        lastInput = performance.now();
        if (moving.current) {
          cancelAnimationFrame(moving.current);
          sendMove();
        }
        void inputs('up', { ...where(e), device: deviceOf(e) }).then(answer);
      }}
      onPointerCancel={e => {
        tell(e, false);
        if (input && !woke) void inputs('cancel', {});
      }}
      onPointerLeave={e => {
        say('-1,-1', false);
        if (input && !woke && e.isPrimary) void inputs('leave', {});
      }}
      onWheel={e => {
        if (!input || woke || !e.deltaY) return;
        lastInput = performance.now();
        void inputs('wheel', { ...where(e), wheel: e.deltaY < 0 ? 1 : -1 }).then(answer);
      }}
      onDragStart={e => e.preventDefault()}>
      <div ref={frame} className="lock-frame" style={{ width: `min(100vw, ${(100 * aspect).toFixed(2)}vh)`, height: `min(100vh, ${(100 / aspect).toFixed(2)}vw)` }}>
        {slices.length > 1 ? <AfterWake still={still} slices={slices} others={s.lib?.settings.otherDisplays ?? 'blur'} />
          : <SignIn still={still} />}
        {/* A plugin's program, woken: its sign-in screen over the sketch, as it draws over Windows'
            own once it takes the screen over, under what the lock screen leaves behind. The same
            program as the lock screen's frames, which stop where they were. */}
        {plugin && woke && (
          <SceneFrames theme={id} width={w} height={ratio ? h : 0} moving={motion()} lock audio={live && sound} still={false}
            query={() => `&phase=credential&mock=${mocks(frame.current)}${point()}`} onFrame={() => setHanded(true)} />
        )}

        <div className="lock-fill" style={leaving}>
          <img className="lock-fill" src={still || undefined} alt="" />
          {video && (
            <WallpaperVideo wallpaper={t.wallpaperRef} fit={t.fit} focus={t.focus} brightness={t.brightness} blur={t.blur} crossfade={t.crossfade} fade={false} onPlaying={() => setStarted(true)}
              style={fade(started, 0)} slices={slices} />
          )}
          {(scene || pieces > 0) && (
            // Its frame and the pieces over it are shown in the same moment, which a style put on only once it has come would miss.
            <SceneFrames theme={id} width={w} height={ratio ? h : 0} moving={scene && motion() && !t.sceneStatic} onFrame={() => { setStarted(true); setFramed(true); }}
              style={plugin || web ? fade(started, 0) : undefined} slots={slots} lock={plugin || web} audio={hears && sound} paused={plugin && woke} front={plugin ? characters : undefined}
              query={web ? webQuery : live ? point : undefined} onRegions={web ? r => { regions.current = r; } : undefined} />
          )}
          {/* A component shown live goes where its first panel is, so that it lies under and over the
              other components as its panels do. */}
          {Array.from({ length: MOST_PIECES + 1 }, (_, level) => (
            <Fragment key={level}>
              {parts?.map((p, k) => (p.level ?? 0) === level && (
                <Fragment key={p.part}>
                  <EnteringPart p={p} go={go} woke={false} leave={0} gone={shownLive.includes(p.instance)} />
                  {settled && input && p.takes && parts.findIndex(q => q.instance === p.instance) === k && (
                    <LiveComponent theme={id} instance={p.instance} query={liveQuery} active={!woke} cover={p.cover}
                      onShown={i => setShownLive(l => l.includes(i) ? l : [...l, i])} onAnswer={answer} />
                  )}
                </Fragment>
              ))}
              {level < MOST_PIECES && <ScenePiece slots={slots} n={level} />}
            </Fragment>
          ))}
          {plugin && <canvas ref={characters} className="lock-characters" style={fade(started, 0)} />}
        </div>
      </div>
      <div className="lock-hint">{woke ? tr('lock.hint.awake') : tr('lock.hint.wake')}</div>
      <div className="lock-actions">
        {/* Turning it on or off starts the program, or the page, again: a plugin's program can only be
            asked for it at its start. */}
        {(hears || !!music) && sound && givesWay && (
          <span className="lock-yield" title={tr('lock.sound.yielding.detail')}>{tr('lock.sound.yielding')}</span>
        )}
        {(hears || !!music) && (
          <Button size="sm" icon={sound ? <Speaker216Regular /> : <SpeakerMute16Regular />} aria-pressed={sound}
            onPointerDown={e => e.stopPropagation()} onClick={() => { soundChosen = !sound; setSound(soundChosen); }}>
            {tr(sound ? 'lock.sound.off' : 'lock.sound.on')}
          </Button>
        )}
        <Button size="sm" className="lock-exit" onPointerDown={e => e.stopPropagation()} onClick={close}>{tr('lock.exit')}</Button>
      </div>
    </div>
  );
}
