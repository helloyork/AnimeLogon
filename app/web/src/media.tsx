// Wallpapers that move play in the page: a video from the wallpaper store, or a scene's frames,
// which the native side renders in its sandbox and hands over one at a time.
import { Fragment, useEffect, useId, useRef, useState, type CSSProperties, type RefObject } from 'react';
import { blendOf, type Blend } from './blend';
import { CENTRE, objectPosition } from './focus';
import { Covered } from './covers';
import { inputSaid } from './editor/heldinput';
import { glassOf, GlassLayer, type PictureGlass } from './glass';
import { calm } from './motion';
import { discard, fetchBody, listen, ORIGIN, send, videoUrl } from './native';
import { getState, setState, type Slice } from './store';
import type { Bound, Fit, Focus, LayerPlaces } from './types';

const OBJECT_FIT: Record<Fit, CSSProperties['objectFit']> = { fill: 'cover', fit: 'contain', stretch: 'fill' };  // as the logon screen fits a wallpaper

const fill: CSSProperties = { position: 'absolute', inset: 0, width: '100%', height: '100%', display: 'block', pointerEvents: 'none' };

// Pictures useFetched has fetched, by URL, as object URLs ('' for one that could not be): each is kept while
// something shows it and for a while after, as the browser keeps an image it has shown, so that the lock-screen
// preview opened again soon shows its still at once.
interface Fetched { object: Promise<string>; users: number; timer: ReturnType<typeof setTimeout> | undefined; gone: boolean }
const fetched = new Map<string, Fetched>();
const KEPT_MS = 10000;
function takeFetched(url: string): Fetched {
  let f = fetched.get(url);
  if (!f) {
    const made: Fetched = { object: Promise.resolve(''), users: 0, timer: undefined, gone: false };
    made.object = fetchBody(url).then(blob => (blob && !made.gone ? URL.createObjectURL(blob) : ''));
    fetched.set(url, f = made);
  }
  clearTimeout(f.timer);
  f.users++;
  return f;
}
function leaveFetched(url: string, f: Fetched) {
  if (--f.users > 0) return;
  f.timer = setTimeout(() => {
    f.gone = true;
    if (fetched.get(url) === f) fetched.delete(url);
    void f.object.then(object => object && URL.revokeObjectURL(object));
  }, KEPT_MS);
}

// The picture at `url` (none for ''), fetched once for every place that shows it, and through shared memory
// (native.ts fetchBody): a still is as large as the display, and the lock-screen preview shows it in two or
// three places. The one before stays until the next has come; the URL itself if it could not be fetched so.
export function useFetched(url: string): string {
  const [got, setGot] = useState<{ url: string; object: string }>({ url: '', object: '' });
  useEffect(() => {
    if (!url) return;
    let alive = true;
    const f = takeFetched(url);
    void f.object.then(object => alive && setGot({ url, object }));
    return () => {
      alive = false;
      leaveFetched(url, f);
    };
  }, [url]);
  return url ? got.object || got.url : '';
}

// A video wallpaper, muted and looping, at the theme's `brightness` and `blur` as the logon screen
// draws it (the pictures around it, drawn natively, already are). `file` is the one of its files the page plays
// (types.ts wallpaperVideo). Its first frame comes in softly over the still under it;
// once it fails to play, the page shows this wallpaper as its still from then on (preview.ts plays), and goes on
// playing the others: one video that cannot be read says nothing of the rest. `playing` fires again each time
// the loop jumps back to the start (and after any stall), so the fade belongs to the first start
// of each video only: replayed at the seam, it showed the still through for a moment.
// `slices`, when spanning: the displays of the wall the element stands for (store.ts wallSlices).
// The logon screen blurs each display on its own, its edges held, by a share of the main display's
// height on every one (app/src/pictures.cpp BlurWallpaper), and so does this.
// `crossfade`, seconds, as the logon screen loops it (overlay/src/looping.h): a second element of the
// same video, waiting at its start, begins that long before the end and fades in over the first,
// which then waits at the start in its turn. At most a third of the video crossfades.
// `focus`, the theme's focal point, which a fill crops around as the logon screen does (focus.ts).
export function WallpaperVideo({ wallpaper, file, fit, focus = CENTRE, brightness = 1, blur = 0, crossfade = 0, fade = true, onPlaying, style, slices = [] }: { wallpaper: string; file: string; fit: Fit; focus?: Focus; brightness?: number; blur?: number; crossfade?: number; fade?: boolean; onPlaying?: () => void; style?: CSSProperties; slices?: Slice[] }) {
  const ref = useRef<HTMLVideoElement>(null);
  const second = useRef<HTMLVideoElement>(null);
  const faded = useRef('');
  const looping = crossfade > 0;
  useEffect(() => {
    const first = ref.current, next = second.current;
    if (!looping || !first || !next) return;
    let playing = first, waiting = next, fading: Animation | null = null, frame = 0;
    for (const v of [first, next]) v.style.zIndex = '';
    first.style.opacity = '';
    next.style.opacity = '0';
    const tick = () => {
      frame = requestAnimationFrame(tick);
      const length = playing.duration;
      if (fading || playing.paused || !(length > 0) || !Number.isFinite(length)) return;
      const seconds = Math.min(crossfade, length / 3);
      if (playing.currentTime < length - seconds) return;
      const incoming = waiting, outgoing = playing;
      incoming.style.zIndex = '1';
      outgoing.style.zIndex = '0';
      incoming.currentTime = 0;
      void incoming.play().catch(() => {});
      fading = incoming.animate([{ opacity: 0 }, { opacity: 1 }], { duration: seconds * 1000, easing: 'linear', fill: 'forwards' });
      fading.onfinish = () => {
        incoming.style.opacity = '1';
        fading?.cancel();
        outgoing.style.opacity = '0';
        outgoing.pause();
        outgoing.currentTime = 0;
        playing = incoming;
        waiting = outgoing;
        fading = null;
      };
    };
    // A video whose length is not known yet starts again with a cut, as it would without a crossfade.
    const ended = (e: Event) => {
      if (e.target !== playing || fading) return;
      playing.currentTime = 0;
      void playing.play().catch(() => {});
    };
    frame = requestAnimationFrame(tick);
    for (const v of [first, next]) v.addEventListener('ended', ended);
    return () => {
      cancelAnimationFrame(frame);
      fading?.cancel();
      for (const v of [first, next]) v.removeEventListener('ended', ended);
      next.pause();
    };
  }, [looping, crossfade, wallpaper]);
  const filterId = 'blur' + useId().replace(/[^a-zA-Z0-9]/g, '');
  // The blur's standard deviation is a share of the height of the display the element stands for;
  // a crop around a focal point other than the middle depends on the element's shape too.
  const [size, setSize] = useState({ width: 0, height: 0 });
  const focused = fit === 'fill' && (focus[0] !== 0.5 || focus[1] !== 0.5);
  useEffect(() => {
    const v = ref.current;
    if (!v || (!blur && !focused)) return;
    const measure = () => setSize({ width: v.clientWidth, height: v.clientHeight });
    const watch = new ResizeObserver(measure);
    watch.observe(v);
    measure();
    return () => watch.disconnect();
  }, [blur, focused]);
  const [natural, setNatural] = useState({ width: 0, height: 0 });
  const measured = (v: HTMLVideoElement) => {
    if (v.videoWidth !== natural.width || v.videoHeight !== natural.height) setNatural({ width: v.videoWidth, height: v.videoHeight });
  };
  const position = objectPosition(fit, focus, natural.width, natural.height, size.width, size.height);
  const wall = slices.length > 1;
  const main = slices.find(s => s.primary) ?? slices[0];
  const sigma = blur > 0 ? (blur / 100) * size.height * (wall ? main.h : 1) : 0;
  // Filling the element, the edges are held as the logon screen holds them: an SVG blur whose
  // colours are divided by their coverage, so nothing fades towards the edges. With bars (fit), the
  // picture is blurred over the black around it, as there. On a wall, each display's part is cut out,
  // blurred alone and divided by its coverage in the same way, so that nothing crosses from one
  // display to the next.
  const filters = [
    sigma > 0 ? (fit === 'fit' ? `blur(${sigma.toFixed(2)}px)` : `url(#${filterId})`) : '',
    brightness < 1 ? `brightness(${brightness})` : '',
  ].filter(Boolean).join(' ');
  useEffect(() => {
    const v = ref.current;
    if (!v) return;
    v.muted = true;
    v.play().catch(() => {});
  }, [wallpaper]);
  const px = (s: Slice) => ({ x: (s.x * size.width).toFixed(2), y: (s.y * size.height).toFixed(2), width: (s.w * size.width).toFixed(2), height: (s.h * size.height).toFixed(2) });
  return (
    <>
    {sigma > 0 && fit !== 'fit' && !wall && (
      <svg width="0" height="0" aria-hidden="true" style={{ position: 'absolute' }}>
        <filter id={filterId} x="0" y="0" width="1" height="1" colorInterpolationFilters="sRGB">
          <feGaussianBlur stdDeviation={sigma.toFixed(2)} edgeMode="duplicate" />
          <feComponentTransfer><feFuncA type="table" tableValues="1 1" /></feComponentTransfer>
        </filter>
      </svg>
    )}
    {sigma > 0 && fit !== 'fit' && wall && (
      <svg width="0" height="0" aria-hidden="true" style={{ position: 'absolute' }}>
        <filter id={filterId} filterUnits="userSpaceOnUse" x="0" y="0" width={size.width} height={size.height} colorInterpolationFilters="sRGB">
          {/* Filter primitives stand directly in the filter, three for each display. */}
          {slices.map((s, i) => (
            <Fragment key={s.key}>
              <feOffset in="SourceGraphic" dx="0" dy="0" {...px(s)} result={`cut${i}`} />
              <feGaussianBlur in={`cut${i}`} stdDeviation={sigma.toFixed(2)} {...px(s)} result={`soft${i}`} />
              <feComponentTransfer in={`soft${i}`} {...px(s)} result={`held${i}`}><feFuncA type="table" tableValues="1 1" /></feComponentTransfer>
            </Fragment>
          ))}
          <feMerge>{slices.map((s, i) => <feMergeNode key={s.key} in={`held${i}`} />)}</feMerge>
        </filter>
      </svg>
    )}
    {(() => {
      const look: CSSProperties = { ...fill, objectFit: OBJECT_FIT[fit] || 'cover', ...position, ...(filters ? { filter: filters } : {}) };
      const video = (
        <video
          ref={ref}
          src={videoUrl(wallpaper, file)}
          muted
          loop={!looping}
          playsInline
          preload="auto"
          aria-hidden="true"
          style={looping ? look : { ...look, ...style }}
          onLoadedMetadata={e => measured(e.currentTarget)}
          onPlaying={e => {
            if (faded.current !== wallpaper) {
              faded.current = wallpaper;
              if (fade && !calm()) e.currentTarget.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 150, easing: 'linear' });
            }
            onPlaying?.();
          }}
          onError={() => {
            const { unplayable } = getState();
            if (!unplayable.includes(wallpaper)) setState({ unplayable: [...unplayable, wallpaper] });
          }}
        />
      );
      if (!looping) return video;
      // The two stand in one box, which takes what the caller gives the video; their own opacity is
      // the crossfade's. The box keeps their stacking to itself: the one fading in is raised over the
      // other, and would otherwise rise over whatever the page lays over the video, its components.
      return (
        <div style={{ ...fill, isolation: 'isolate', ...style }}>
          {video}
          <video ref={second} src={videoUrl(wallpaper, file)} muted playsInline preload="auto" aria-hidden="true" style={{ ...look, opacity: 0 }} />
        </div>
      );
    })()}
    </>
  );
}

// A panel that moves -- one that holds a spectrum, moving with what this computer plays, or one that
// moves on its own: a CSS animation, words scrolling round -- drawn by the native side as it is each
// moment, cut to what it can touch (livepanels.h), and laid here where the panel is, over a parent that
// covers the whole display. A frame is asked for when the last one says (X-Live-Next): a step of the
// components' frame rate cap while the panel moves (sixty a second at most), a few times a second
// while it does not, when the answer is empty unless something in it changed; and a frame is often
// only the part that changed (X-Part-Patch), put over the last on a canvas. Its pixels come through memory
// shared with the page (X-Part-Shared, sharedMemory below), which is kept from frame to frame, and which the
// request names; where memory cannot be shared, as bitmaps. Nothing is asked for while the page is hidden. `query` gives the display's size (w=&h=) and, for the lock-screen preview,
// lock=1, for the library's picture library=1. `first` is a picture already fetched, shown until the
// next. Its glass (X-Part-Glass) is drawn under it with the browser's backdrop-filter (glass.tsx),
// unless `glass` is false: where its parent fades it, and draws its glass itself.
// `hidden`: not shown for now, while it goes on drawing its frames, so that it is ready the moment it
// is shown again. `rev` numbers the theme's picture meanwhile: a newer one is asked after at once, rather
// than when the next frame is due, and `onFrame` says which one the frame put there is as new as. `onGlass` is told its
// glass whenever that changes. `cover`: where what covers it is served, when a layer of the theme is over it
// (covers.tsx), which covers its glass too. One that blends with the wallpaper (X-Part-Blend) is blended
// with what is under it here (blend.ts).
export function MovingFrames({ theme, part, query, first, glass = true, hidden = false, rev, onFrame, onGlass, cover }: {
  theme: string; part: string; query: string; first?: { url: string; box: number[] }; glass?: boolean; hidden?: boolean;
  rev?: number; onFrame?: (part: string, rev: number) => void; onGlass?: (part: string, glass: PictureGlass | null) => void; cover?: string;
}) {
  const canvas = useRef<HTMLCanvasElement>(null);
  const latest = useRef({ rev, onFrame, onGlass });
  const askNow = useRef(() => {});
  useEffect(() => {
    const newer = latest.current.rev !== undefined && rev !== undefined && rev !== latest.current.rev;
    latest.current = { rev, onFrame, onGlass };
    if (newer) askNow.current();
  });
  const [shownGlass, setShownGlass] = useState<PictureGlass | null>(null);
  const [blend, setBlend] = useState<Blend>();
  useEffect(() => {
    // The first frame is drawn afresh: one given last to a page that has since gone is not here to keep.
    let active = true, timer = 0, frame = 0, fails = 0, fresh = !first, placed = '', glassSaid = '', asking = false, again = false, read = 0;
    // Where the canvas goes and what it shows change together, in the same paint.
    const place = (box: string) => {
      const el = canvas.current;
      if (!el || box === placed) return;
      placed = box;
      const [x0, y0, x1, y1] = box.split(',').map(Number);
      Object.assign(el.style, { left: `${x0 * 100}%`, top: `${y0 * 100}%`, width: `${(x1 - x0) * 100}%`, height: `${(y1 - y0) * 100}%` });
      el.style.display = x1 > x0 && y1 > y0 ? 'block' : 'none';
    };
    const later = (ms: number) => {
      if (!active) return;
      // No sooner than the page's next paint.
      if (ms <= 0) frame = requestAnimationFrame(() => void next());
      else timer = window.setTimeout(next, ms);
    };
    const next = async () => {
      if (!active) return;
      if (document.hidden) return later(500);
      const asked = performance.now(), of = latest.current.rev;
      let wait = 1000;
      asking = true;
      again = false;
      // Its body is read only where the frame comes as a bitmap: from memory, or empty, it is given up (discard).
      let response: Response | undefined;
      try {
        response = await fetch(`${ORIGIN}moving/${theme}/${part}.bmp?${query}${webview ? `&shared=1&memory=${read}` : ''}${fresh ? '&fresh=1' : ''}`, { cache: 'no-store' });
        if (!active) return;
        const said = Number(response.headers.get('X-Live-Next'));
        if (response.status === 200) {
          const [token, width, height] = response.headers.get('X-Part-Shared')?.split(',').map(Number) ?? [];
          const memory = token ? await sharedMemory(token) : null;
          if (token && !memory) throw new Error('no shared memory');
          if (token && token !== read) {
            readShared(token, 1);
            // Gone meanwhile, and what it read before let go of already.
            if (!active) return readShared(token, -1);
            if (read) readShared(read, -1);
            read = token;
          }
          // Decoded before it is put on the canvas, so that it never shows half there. From memory it is read at
          // once: the native side writes the next there only when it is asked for it.
          const picture = memory ? new ImageData(new Uint8ClampedArray(memory, 0, width * height * 4), width, height) : await createImageBitmap(await response.blob());
          const el = canvas.current, g = el?.getContext('2d');
          const put = (x: number, y: number) => {
            if (picture instanceof ImageData) return g!.putImageData(picture, x, y);
            g!.clearRect(x, y, picture.width, picture.height);
            g!.drawImage(picture, x, y);
            picture.close();
          };
          if (!active || !el || !g) return picture instanceof ImageData ? undefined : picture.close();
          const patch = response.headers.get('X-Part-Patch');
          if (patch && !fresh) {
            const [x0, y0] = patch.split(',').map(Number);
            put(x0, y0);
          } else {
            if (el.width !== picture.width) el.width = picture.width;
            if (el.height !== picture.height) el.height = picture.height;
            put(0, 0);
          }
          place(response.headers.get('X-Part-Box') || '0,0,0,0');
          const glassText = response.headers.get('X-Part-Glass') || '';
          if (glassText !== glassSaid) {
            glassSaid = glassText;
            const said = glassOf(response);
            setShownGlass(said);
            latest.current.onGlass?.(part, said);
          }
          fresh = false;
        }
        if (response.status === 200 || response.status === 204) {
          fails = 0;
          setBlend(blendOf(response));
          wait = Number.isFinite(said) && response.headers.has('X-Live-Next') ? Math.max(0, said - (performance.now() - asked)) : 250;
          if (of !== undefined) latest.current.onFrame?.(part, of);
        } else wait = ++fails < 20 ? 250 : 2000;
      } catch {
        wait = ++fails < 20 ? 250 : 2000;
      } finally {
        discard(response);
      }
      asking = false;
      later(again ? 0 : wait);
    };
    askNow.current = () => {
      if (asking) return void (again = true);
      clearTimeout(timer);
      cancelAnimationFrame(frame);
      void next();
    };
    (async () => {
      // The picture given, on the canvas before any frame is put over it: the next may be a part of it.
      if (first) {
        try {
          const picture = new Image();
          picture.src = first.url;
          await picture.decode();
          const el = canvas.current, g = el?.getContext('2d');
          if (active && el && g) {
            el.width = picture.naturalWidth;
            el.height = picture.naturalHeight;
            g.drawImage(picture, 0, 0);
            place(first.box.join(','));
          }
        } catch {
          fresh = true;
        }
      }
      if (active) next();
    })();
    return () => {
      active = false;
      clearTimeout(timer);
      cancelAnimationFrame(frame);
      if (read) readShared(read, -1);
    };
  }, [theme, part, query]);
  return (
    <>
      {glass && shownGlass && (
        <GlassLayer glass={shownGlass.glass} width={shownGlass.width} height={shownGlass.height} style={hidden ? { visibility: 'hidden' } : undefined}
          covers={cover ? { [part.slice(0, part.lastIndexOf('.'))]: cover } : undefined} />
      )}
      <Covered by={cover} blend={blend}>
        <canvas ref={canvas} aria-hidden="true" style={{ position: 'absolute', display: 'none', pointerEvents: 'none', mixBlendMode: blend, visibility: hidden ? 'hidden' : undefined }} />
      </Covered>
    </>
  );
}

// Puts a picture where a box says ("x0,y0,x1,y1" or [x0, y0, x1, y1], in fractions of the frame), or
// over the whole frame without one.
function place(el: HTMLElement, box: string | number[] | null | undefined) {
  const b = typeof box === 'string' ? box.split(',').map(Number) : box;
  const [x0, y0, x1, y1] = b && b.length === 4 && b.every(Number.isFinite) ? b : [0, 0, 1, 1];
  Object.assign(el.style, { inset: 'auto', left: `${x0 * 100}%`, top: `${y0 * 100}%`, width: `${(x1 - x0) * 100}%`, height: `${(y1 - y0) * 100}%` });
}

// The memory frames come through (host.cpp SharedFrame), as WebView2 hands it over, by the
// token the native side gave it, and how many SceneFrames read each.
type WebView = {
  addEventListener(type: 'sharedbufferreceived', listener: (e: { additionalData?: { sceneFrames?: number }; getBuffer(): ArrayBuffer }) => void): void;
  releaseBuffer(buffer: ArrayBuffer): void;
};
const webview = (window as unknown as { chrome?: { webview?: WebView } }).chrome?.webview;
const shared = new Map<number, ArrayBuffer>();
const sharedReaders = new Map<number, number>();
const sharedAwaited = new Map<number, ((buffer: ArrayBuffer | null) => void)[]>();
webview?.addEventListener('sharedbufferreceived', e => {
  const token = Number(e.additionalData?.sceneFrames);
  if (!token) return;
  const buffer = e.getBuffer();
  shared.set(token, buffer);
  sharedAwaited.get(token)?.forEach(ok => ok(buffer));
  sharedAwaited.delete(token);
});
// The memory of `token`, once it has come (it is posted as the response that names it is sent, and
// the two may arrive in either order); null if it does not come.
function sharedMemory(token: number): Promise<ArrayBuffer | null> {
  const known = shared.get(token);
  if (known) return Promise.resolve(known);
  return new Promise(ok => {
    sharedAwaited.set(token, [...(sharedAwaited.get(token) ?? []), ok]);
    setTimeout(() => ok(shared.get(token) ?? null), 3000);
  });
}
function readShared(token: number, by: number) {
  const n = (sharedReaders.get(token) ?? 0) + by;
  if (n > 0) return void sharedReaders.set(token, n);
  sharedReaders.delete(token);
  const buffer = shared.get(token);
  shared.delete(token);
  if (buffer) webview?.releaseBuffer(buffer);
}

// `width` x `height` pixels of straight R G B A at `offset` of `memory`, onto `canvas`.
function paint(canvas: HTMLCanvasElement, memory: ArrayBuffer, offset: number, width: number, height: number) {
  if (canvas.width !== width) canvas.width = width;
  if (canvas.height !== height) canvas.height = height;
  canvas.getContext('2d')?.putImageData(new ImageData(new Uint8ClampedArray(memory, offset, width * height * 4), width, height), 0, 0);
}

// A plugin's characters, cut to their box (in fractions of a frame `frameWidth` x `frameHeight`), onto
// `canvas` at the frame's own size where the box puts them, the canvas over the whole frame. Laid over
// the frame as the frame's own canvas is, the two are scaled alike. A canvas cut to the box and placed
// by it would be put on whole pixels of the screen by itself, a fraction of a pixel away from the
// characters under it, and away by another fraction each frame as the box follows their movement: the
// characters seemed to shift all the time.
function paintCharacters(canvas: HTMLCanvasElement, frameWidth: number, frameHeight: number, box: string | number[],
  put: (g: CanvasRenderingContext2D, x: number, y: number) => void) {
  const b = typeof box === 'string' ? box.split(',').map(Number) : box;
  if (canvas.width !== frameWidth) canvas.width = frameWidth;
  if (canvas.height !== frameHeight) canvas.height = frameHeight;
  const g = canvas.getContext('2d');
  if (!g) return;
  g.clearRect(0, 0, frameWidth, frameHeight);
  if (b.length === 4 && b.every(Number.isFinite)) put(g, Math.round(b[0] * frameWidth), Math.round(b[1] * frameHeight));
  place(canvas, null);
}

// Where a scene is divided at its layers, or a picture at layers of its own, for components to lie between them
// (app/src/parts.h), each frame comes as the lowest part and the pieces over it. The page lays its components in
// between, so that each piece covers those under it as it moves:
//   SceneFrames, the components under every piece, ScenePiece 0, those over it, ScenePiece 1, ...
// A piece is two pictures: what covers, and the light it gives beyond that, which is added to what is under it. Both
// are canvases over the whole frame (paintCharacters). Nothing between them and the element that holds the frame may
// make a stacking context (blend.ts).
// As many as the native side ever gives are always there: a frame can have another number of them than the page has
// heard of, and shows whole then too. That is as many as a plugin's picture can have layers, a scene's fewer (pluginipc.h
// kLayerSlots, layers.h kMaxDivisions; test/pieces.test.mjs).
export const MOST_PIECES = 8;
type PieceCanvases = { over: HTMLCanvasElement | null; light: HTMLCanvasElement | null };
export type PieceSlots = RefObject<PieceCanvases[]>;
type FramePiece = { x: number; y: number; width: number; height: number; offset: number; light: number };
export const usePieceSlots = (): PieceSlots => useRef(Array.from({ length: MOST_PIECES }, () => ({ over: null, light: null })));

export function ScenePiece({ slots, n }: { slots: PieceSlots; n: number }) {
  return (
    <>
      <canvas ref={el => { slots.current[n].over = el; }} data-piece={n} aria-hidden="true" style={{ ...fill, display: 'none' }} />
      <canvas ref={el => { slots.current[n].light = el; }} data-light={n} aria-hidden="true" style={{ ...fill, display: 'none', mixBlendMode: 'plus-lighter' }} />
    </>
  );
}

// The pieces of a frame `width` x `height` at their places, and none in the slots it has no piece for.
function paintPieces(slots: PieceCanvases[], memory: ArrayBuffer | null, width: number, height: number, pieces: FramePiece[]) {
  slots.forEach((slot, n) => {
    const p = pieces[n], shown = !!memory && !!p && p.width > 0 && p.height > 0;
    const put = (canvas: HTMLCanvasElement | null, offset: number) => {
      if (!canvas) return;
      canvas.style.display = shown && offset >= 0 ? 'block' : 'none';
      if (!shown || offset < 0) return;
      const sized = canvas.width === width && canvas.height === height;
      if (!sized) Object.assign(canvas, { width, height });
      const g = canvas.getContext('2d');
      if (sized) g?.clearRect(0, 0, width, height);
      g?.putImageData(new ImageData(new Uint8ClampedArray(memory!, offset, p.width * p.height * 4), p.width, p.height), p.x, p.y);
    };
    put(slot.over, p?.offset ?? -1);
    put(slot.light, p?.light ?? -1);
  });
}

// Where the moment a scene's frames are drawn at comes from, when not from the time since they began: the moment
// now, in seconds; whether it is held there; and a way to hear of it being set, played or held (editor/stageclock.ts).
export interface FrameClock {
  time(): number;
  held(): boolean;
  subscribe(f: () => void): () => void;
}
// How often a frame held by its clock is asked for again with nothing changed (host.cpp lets a renderer go after 30 s).
const HELD_MS = 10000;

// Those that show one picture of the open project's scene, to be asked for again after each edit.
const edited = new Set<() => void>();
listen(m => {
  if (edited.size && ['project', 'projectAnswer'].includes(m.type)) edited.forEach(f => f());
});

// A scene's frames at `width` x `height` (0: the theme's own shape). With `moving`, frames follow
// one another; otherwise one frame is shown, and fetched again whenever `refresh` changes. Frames come
// through memory shared with the page, the response saying where in it they are, and are put on a
// canvas; where memory cannot be shared, as bitmaps. When nothing new has been drawn, the answer is
// 204, and the page asks again shortly; so it does when a single frame is older than what it was asked
// for after (X-Scene-More), as while a setting is dragged.
// A plugin's program draws them as well (host.cpp PluginFrame), which can say more:
// - `front` is where its characters go again, alone, over the components, from the same frame;
// - a frame of the sign-in screen is the characters over nothing, cut to where they are (its box);
// - `lock` asks for the lock screen preview's own program, apart from the theme page's, with its
//   sound when `audio`;
// - `query` adds to each request as it is made: the phase, the stand-in controls, the pointer.
// A web wallpaper's page is drawn by web.exe (host.cpp WebFrame), whose frames say where the page takes
// clicks: `onRegions` hears of them, in fractions of the frame (none: anywhere). With `audio` its sound
// plays as well, from a page of its own.
// The open project's scene is drawn as it is edited (host_stage.cpp), and each frame says where its layers
// are in it: `onLayers` hears of them as the frame is put on the canvas. Such frames follow one another
// faster (X-Scene-Step), so that an edit is seen at once; where one is shown, it is fetched again after an
// edit.
// `slots` are where a frame's pieces go, painted together with what is under them: the components are between
// them (ScenePiece). A picture that is divided comes this way too, as one frame, and is not sent again while it is
// the same.
// `clock`, where given, says the moment each frame is of, in place of the time since the frames began. While
// it is held, a single frame of the moment held is asked for, as where frames do not follow one another, and
// again whenever the clock is set or the project is edited; its frames go on from where it is once it plays.
// `paused` keeps the frame shown and fetches no more until it is false again. Without `still`,
// nothing shows until the first frame; with a URL for it, that picture shows until then (the lock-screen
// preview has the still already). `onFrame` is told what `query` added to the request it answers.
// The canvas a frame is put on says the moment it was drawn at, in seconds, where the native side says so
// (data-time, from X-Scene-Time).
// What the renderer of a project's stage said it costs with its newest frame (X-Scene-Cost): the graphics
// card's milliseconds and the bytes of its memory it takes, and when that was said (performance.now()).
export const sceneCost = { milliseconds: 0, bytes: 0, at: 0 };

export function SceneFrames({ theme, width, height = 0, moving, refresh = 0, onBounds, onLayers, onFrame, onRegions, style, front, slots, lock, audio, query, paused, clock, still = true }: {
  theme: string;
  width: number;
  height?: number;
  moving: boolean;
  refresh?: number;
  onBounds?: (bounds: Bound[]) => void;
  onLayers?: (layers: LayerPlaces) => void;
  onFrame?: (asked: string) => void;
  onRegions?: (regions: number[][]) => void;
  style?: CSSProperties;
  front?: RefObject<HTMLCanvasElement | null>;
  slots?: PieceSlots;
  lock?: boolean;
  audio?: boolean;
  query?: () => string;
  paused?: boolean;
  clock?: FrameClock;
  still?: boolean | string;
}) {
  const img = useRef<HTMLImageElement>(null);
  const canvas = useRef<HTMLCanvasElement>(null);
  const kick = useRef<() => void>(() => {});
  const callbacks = useRef({ onBounds, onLayers, onFrame, onRegions, query, front, slots, clock });
  callbacks.current = { onBounds, onLayers, onFrame, onRegions, query, front, slots, clock };
  const hold = useRef(!!paused);
  hold.current = !!paused;
  const size = `w=${width}${height ? '&h=' + height : ''}`;
  const own = `${lock ? '&for=lock' : ''}${audio ? '&audio=1' : ''}`;
  // The still under the frames, given or its own, put in the image once it has come -- unless a frame
  // that came as a bitmap shows there already (`framedImage`, until the frames start again).
  const ownStill = useFetched(still === true ? `${ORIGIN}lock/${theme}/still.bmp?${size}` : '');
  const stillUrl = typeof still === 'string' ? still : ownStill;
  const framedImage = useRef(false);
  useEffect(() => {
    if (img.current && stillUrl && !framedImage.current) img.current.src = stillUrl;
  }, [stillUrl]);
  // What is drawn, whatever its size, and whether this is leaving the page: frames that end because the
  // size changed go on from the same scene (host.cpp SceneKey draws at a few widths), and the memory
  // they come through (`read`, its token) is kept for them.
  const drawn = `${theme}${own}${moving}`;
  const latest = useRef(drawn);
  latest.current = drawn;
  const leaving = useRef(false);
  const read = useRef(0);
  // The size frames were asked at before the page was resized, for the first frame at the new one to say: a
  // plugin's program or a web wallpaper's page goes on from there rather than starting again (host.cpp SceneFrame).
  const was = useRef('');
  useEffect(() => {
    leaving.current = false;
    return () => { leaving.current = true; };
  }, []);

  useEffect(() => {
    // `fresh`: the first is sent whatever a page before this one was given.
    let active = true, timer = 0, urls: string[] = [], attempts = 0, serial = 0, fresh = true, usual = 33, missed = 0, askedHere = false;
    // A request on its way, and another wanted once it is answered: one asked for each time the clock is dragged
    // would leave every answer out of date by the time it came, and nothing would show until the drag stopped.
    let busy = false, pending = false;
    const started = performance.now();
    // Which of the two shows: the canvas for frames through shared memory, the image otherwise.
    const show = (onCanvas: boolean) => {
      if (canvas.current) canvas.current.style.display = onCanvas ? 'block' : 'none';
      if (img.current) img.current.style.visibility = onCanvas ? 'hidden' : '';
    };
    const characters = (put: ((c: HTMLCanvasElement) => void) | null) => {
      const c = callbacks.current.front?.current;
      if (!c) return;
      if (put) put(c);
      c.style.display = put ? 'block' : 'none';
    };
    const next = async () => {
      if (!active || hold.current) return;
      if (document.hidden) {
        timer = window.setTimeout(run, 500);
        return;
      }
      // Frames that follow one another, or one at a time: where they do not move, and while the clock is held.
      const clock = callbacks.current.clock, live = moving && !clock?.held();
      const ticket = ++serial, asked = performance.now(), time = clock ? clock.time() * 1000 : moving ? asked - started : 0;
      let step = 33;
      // Read where a frame came; given up where none did, or it is no longer wanted (discard).
      let response: Response | undefined;
      try {
        const more = callbacks.current.query?.() ?? '', from = was.current ? `&was=${was.current}` : '';
        was.current = '';
        askedHere = true;
        response = await fetch(`${ORIGIN}scene/${theme}.bmp?${size}${own}&t=${Math.max(0, time).toFixed(3)}&motion=${live ? 1 : 0}${fresh ? '&fresh=1' : ''}${from}${more}`, { cache: 'no-store' });
        if (!active || ticket !== serial) return;
        if (response.status === 204) {
          // Not drawn yet. One of sixty a second is asked for again at once, or it would be late; not for long, as
          // there may be nothing new to draw.
          timer = window.setTimeout(run, usual < 20 && ++missed < 4 ? 1 : 8);
          return;
        }
        if (response.ok && response.headers.get('X-Scene-Shared')) {
          const at: { same?: boolean; token: number; width: number; height: number; box: number[] | null; pieces?: FramePiece[];
            front: { offset: number; width: number; height: number; box: number[] } | null } = await response.json();
          if (!active || ticket !== serial) return;
          if (at.same) {
            attempts = 0;
            callbacks.current.onFrame?.(more);
            if (live) timer = window.setTimeout(run, 250);
            else if (clock) timer = window.setTimeout(run, HELD_MS);
            return;
          }
          const memory = await sharedMemory(at.token);
          if (!active || ticket !== serial) return;
          if (!memory) throw new Error('no shared memory');
          if (read.current !== at.token) {
            readShared(at.token, 1);
            if (read.current) readShared(read.current, -1);
            read.current = at.token;
          }
          // Read at once: the native side writes the next frame there only when it is asked for it.
          if (canvas.current) {
            if (at.width > 0 && at.height > 0) paint(canvas.current, memory, 0, at.width, at.height);
            else canvas.current.width = canvas.current.height = 1;
            if (at.box || canvas.current.style.left) place(canvas.current, at.box);
          }
          paintPieces(callbacks.current.slots?.current ?? [], memory, at.width, at.height, at.pieces ?? []);
          fresh = false;
          const f = at.front;
          characters(f && f.width > 0 && f.height > 0 && at.width > 0 && at.height > 0 ? c => paintCharacters(c, at.width, at.height, f.box,
            (g, x, y) => g.putImageData(new ImageData(new Uint8ClampedArray(memory, f.offset, f.width * f.height * 4), f.width, f.height), x, y)) : null);
          show(true);
          callbacks.current.onFrame?.(more);
        } else if (response.ok) {
          const blob = await response.blob();
          if (!active || ticket !== serial) return;
          const said = response.headers.get('X-Scene-Front')?.split(' ');
          const cut = said ? Number(said[0]) : blob.size;
          const url = URL.createObjectURL(blob.slice(0, cut, 'image/bmp'));
          // Both decoded before either shows, so that the characters over the components are those
          // of the frame under them.
          const frame = new Image();
          const [, people] = await Promise.all([
            (() => { frame.src = url; return frame.decode().catch(() => {}); })(),
            said ? createImageBitmap(blob.slice(cut, blob.size, 'image/bmp')).catch(() => null) : Promise.resolve(null),
          ]);
          if (!active || ticket !== serial) {
            URL.revokeObjectURL(url);
            people?.close();
            return;
          }
          const old = urls;
          urls = [url];
          const box = response.headers.get('X-Scene-Box');
          if (img.current) {
            if (box || img.current.style.left) place(img.current, box);
            img.current.src = url;
            framedImage.current = true;
            img.current.decode().then(() => callbacks.current.onFrame?.(more), () => {});
          }
          characters(people && said ? c => {
            if (frame.naturalWidth > 0 && frame.naturalHeight > 0) {
              paintCharacters(c, frame.naturalWidth, frame.naturalHeight, said[1], (g, x, y) => g.drawImage(people, x, y));
              return;
            }
            c.width = people.width;
            c.height = people.height;
            c.getContext('2d')?.drawImage(people, 0, 0);
            place(c, said[1]);
          } : null);
          people?.close();
          paintPieces(callbacks.current.slots?.current ?? [], null, 0, 0, []);
          show(false);
          old.forEach(u => URL.revokeObjectURL(u));
        } else if (++attempts > 100) return;
        if (response.ok) {
          const rectangles = response.headers.get('X-Scene-Bounds');
          if (rectangles) callbacks.current.onBounds?.(JSON.parse(rectangles));
          const layers = response.headers.get('X-Scene-Layers');
          if (layers) {
            callbacks.current.onLayers?.(JSON.parse(layers));
            if (!live) edited.add(again);
            else edited.delete(again);
          }
          const drawnAt = response.headers.get('X-Scene-Time');
          if (drawnAt) for (const el of [canvas.current, img.current]) if (el) el.dataset.time = drawnAt;
          const cost = response.headers.get('X-Scene-Cost')?.split(' ');
          if (cost) Object.assign(sceneCost, { milliseconds: Number(cost[0]) || 0, bytes: Number(cost[1]) || 0, at: performance.now() });
          const input = response.headers.get('X-Scene-Input');
          if (input) inputSaid(input);
          missed = 0;
          step = usual = Number(response.headers.get('X-Scene-Step')) || step;
          const regions = response.headers.get('X-Web-Regions');
          callbacks.current.onRegions?.(regions ? JSON.parse(regions) : []);
          attempts = 0;
          if (!live) {
            if (response.headers.get('X-Scene-More')) timer = window.setTimeout(run, 8);
            // Asked again now and then while held, so that the renderer, which is let go of once nothing has
            // asked for a while, is still there when the clock is next set.
            else if (clock) timer = window.setTimeout(run, HELD_MS);
            return;
          }
        }
      } catch {
        if (++attempts > 100) return;
      } finally {
        discard(response);
      }
      // One frame every 33 ms, or as often as it said, counting the time this one took.
      if (active) timer = window.setTimeout(run, attempts ? 100 : Math.max(0, step - (performance.now() - asked)));
    };
    const run = async () => {
      if (busy) return void (pending = true);
      busy = true;
      try {
        await next();
      } finally {
        busy = false;
        if (pending && active) {
          pending = false;
          clearTimeout(timer);
          timer = window.setTimeout(run, 0);
        }
      }
    };
    const again = kick.current = () => {
      if (busy) return void (pending = true);
      clearTimeout(timer);
      timer = window.setTimeout(run, 0);
    };
    timer = window.setTimeout(run, 0);
    return () => {
      active = false;
      framedImage.current = false;
      edited.delete(again);
      clearTimeout(timer);
      characters(null);
      urls.forEach(u => URL.revokeObjectURL(u));
      const resized = !leaving.current && latest.current === drawn;
      // Resized again before a frame was asked for at this size: what drew before this goes on.
      if (!resized) was.current = '';
      else if (askedHere) was.current = `${width},${height || 0}`;
      // Of another size, they stay with the frame under them until the next.
      if (!resized) paintPieces(callbacks.current.slots?.current ?? [], null, 0, 0, []);
      if (!resized && read.current) {
        readShared(read.current, -1);
        read.current = 0;
      }
      send('sceneStop', { theme, width, height, lock: !!lock, audio: !!audio, resized });
    };
  }, [theme, size, own, moving]);

  useEffect(() => {
    if (refresh) kick.current();
  }, [refresh]);

  useEffect(() => {
    if (!paused) kick.current();
  }, [paused]);

  // The clock set, played or held: the frame of where it is now.
  useEffect(() => clock?.subscribe(() => kick.current()), [clock]);

  return (
    <>
      <img ref={img} alt="" draggable={false} style={{ ...fill, ...(still !== false ? {} : { visibility: 'hidden' }), ...style }} />
      <canvas ref={canvas} style={{ ...fill, display: 'none', ...style }} />
    </>
  );
}
