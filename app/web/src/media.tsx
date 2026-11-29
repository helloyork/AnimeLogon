// Wallpapers that move play in the page: a video from the wallpaper store, or a scene's frames,
// which the native side renders in its sandbox and hands over one at a time.
import { Fragment, useEffect, useId, useRef, useState, type CSSProperties } from 'react';
import { CENTRE, objectPosition } from './focus';
import { calm } from './motion';
import { ORIGIN, send, videoUrl } from './native';
import { setState, type Slice } from './store';
import type { Bound, Fit, Focus } from './types';

const OBJECT_FIT: Record<Fit, CSSProperties['objectFit']> = { fill: 'cover', fit: 'contain', stretch: 'fill' };  // as the logon screen fits a wallpaper

const fill: CSSProperties = { position: 'absolute', inset: 0, width: '100%', height: '100%', display: 'block', pointerEvents: 'none' };

// A video wallpaper, muted and looping, at the theme's `brightness` and `blur` as the logon screen
// draws it (the pictures around it, drawn natively, already are). Its first frame comes in softly over the still under it;
// once a video fails to play, the page shows stills from then on. `playing` fires again each time
// the loop jumps back to the start (and after any stall), so the fade belongs to the first start
// of each video only: replayed at the seam, it showed the still through for a moment.
// `slices`, when spanning: the displays of the wall the element stands for (store.ts wallSlices).
// The logon screen blurs each display on its own, its edges held, by a share of the main display's
// height on every one (app/src/pictures.cpp BlurWallpaper), and so does this.
// `crossfade`, seconds, as the logon screen loops it (overlay/src/looping.h): a second element of the
// same video, waiting at its start, begins that long before the end and fades in over the first,
// which then waits at the start in its turn. At most a third of the video crossfades.
// `focus`, the theme's focal point, which a fill crops around as the logon screen does (focus.ts).
export function WallpaperVideo({ wallpaper, fit, focus = CENTRE, brightness = 1, blur = 0, crossfade = 0, fade = true, onPlaying, style, slices = [] }: { wallpaper: string; fit: Fit; focus?: Focus; brightness?: number; blur?: number; crossfade?: number; fade?: boolean; onPlaying?: () => void; style?: CSSProperties; slices?: Slice[] }) {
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
          src={videoUrl(wallpaper)}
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
          onError={() => setState({ noVideo: true })}
        />
      );
      if (!looping) return video;
      // The two stand in one box, which takes what the caller gives the video; their own opacity is
      // the crossfade's. The box keeps their stacking to itself: the one fading in is raised over the
      // other, and would otherwise rise over whatever the page lays over the video, its components.
      return (
        <div style={{ ...fill, isolation: 'isolate', ...style }}>
          {video}
          <video ref={second} src={videoUrl(wallpaper)} muted playsInline preload="auto" aria-hidden="true" style={{ ...look, opacity: 0 }} />
        </div>
      );
    })()}
    </>
  );
}

// A panel that holds a spectrum, moving with what this computer plays: the native side draws it
// as it is each moment, cut to what it can touch (livespectrum.h), and this lays each picture where
// the panel is, over a parent that covers the whole display. About thirty pictures a second while
// the page is shown. `query` gives the display's size (w=&h=) and, for the lock-screen preview,
// lock=1. `first` is a picture already fetched, shown until the next.
export function SpectrumFrames({ theme, part, query, first }: { theme: string; part: string; query: string; first?: { url: string; box: number[] } }) {
  const img = useRef<HTMLImageElement>(null);
  const [box, setBox] = useState<number[] | null>(first?.box ?? null);
  useEffect(() => {
    let active = true, timer = 0, url = '', attempts = 0, shownBox = (first?.box ?? []).join(',');
    const next = async () => {
      if (!active) return;
      if (document.hidden) {
        timer = window.setTimeout(next, 500);
        return;
      }
      const asked = performance.now();
      try {
        const response = await fetch(`${ORIGIN}spectrum/${theme}/${part}.png?${query}`, { cache: 'no-store' });
        if (!active) return;
        if (response.ok) {
          const blob = await response.blob();
          if (!active) return;
          const fresh = URL.createObjectURL(blob), old = url;
          url = fresh;
          const where = response.headers.get('X-Part-Box') || '';
          if (where && where !== shownBox) {
            shownBox = where;
            setBox(where.split(',').map(Number));
          }
          if (img.current) img.current.src = fresh;
          if (old) requestAnimationFrame(() => URL.revokeObjectURL(old));
          attempts = 0;
        } else ++attempts;
      } catch {
        ++attempts;
      }
      // One picture every 33 ms, counting the time this one took.
      if (active && attempts < 100) timer = window.setTimeout(next, attempts ? 250 : Math.max(0, 33 - (performance.now() - asked)));
    };
    timer = window.setTimeout(next, 0);
    return () => {
      active = false;
      clearTimeout(timer);
      if (url) URL.revokeObjectURL(url);
    };
  }, [theme, part, query]);
  if (!box) return <img ref={img} alt="" draggable={false} style={{ display: 'none' }} />;
  const [x0, y0, x1, y1] = box;
  const at: CSSProperties = {
    position: 'absolute', left: `${x0 * 100}%`, top: `${y0 * 100}%`, width: `${(x1 - x0) * 100}%`, height: `${(y1 - y0) * 100}%`,
    display: 'block', pointerEvents: 'none',
  };
  return <img ref={img} alt="" draggable={false} src={first?.url} style={at} />;
}

// A scene's frames at `width` x `height` (0: the theme's own shape). With `moving`, frames follow
// one another; otherwise one frame is shown, and fetched again whenever `refresh` changes.
export function SceneFrames({ theme, width, height = 0, moving, refresh = 0, onBounds, onFrame, style }: {
  theme: string;
  width: number;
  height?: number;
  moving: boolean;
  refresh?: number;
  onBounds?: (bounds: Bound[]) => void;
  onFrame?: () => void;
  style?: CSSProperties;
}) {
  const img = useRef<HTMLImageElement>(null);
  const kick = useRef<() => void>(() => {});
  const callbacks = useRef({ onBounds, onFrame });
  callbacks.current = { onBounds, onFrame };
  const size = `w=${width}${height ? '&h=' + height : ''}`;

  useEffect(() => {
    let active = true, timer = 0, url = '', attempts = 0, serial = 0;
    const started = performance.now();
    const next = async () => {
      if (!active) return;
      if (document.hidden) {
        timer = window.setTimeout(next, 500);
        return;
      }
      const ticket = ++serial, time = moving ? performance.now() - started : 0;
      try {
        const response = await fetch(`${ORIGIN}scene/${theme}.bmp?${size}&t=${time.toFixed(1)}&motion=${moving ? 1 : 0}`, { cache: 'no-store' });
        if (!active || ticket !== serial) return;
        if (response.ok) {
          const blob = await response.blob();
          if (!active || ticket !== serial) return;
          const fresh = URL.createObjectURL(blob), old = url;
          url = fresh;
          if (img.current) {
            img.current.src = fresh;
            img.current.decode().then(() => callbacks.current.onFrame?.(), () => {});
          }
          if (old) URL.revokeObjectURL(old);
          const rectangles = response.headers.get('X-Scene-Bounds');
          if (rectangles) callbacks.current.onBounds?.(JSON.parse(rectangles));
          attempts = 0;
          if (!moving) return;
        } else if (++attempts > 100) return;
      } catch {
        if (++attempts > 100) return;
      }
      if (active) timer = window.setTimeout(next, attempts ? 100 : 33);
    };
    kick.current = () => {
      clearTimeout(timer);
      timer = window.setTimeout(next, 0);
    };
    timer = window.setTimeout(next, 0);
    return () => {
      active = false;
      clearTimeout(timer);
      if (url) URL.revokeObjectURL(url);
      send('sceneStop', { theme, width, height });
    };
  }, [theme, size, moving]);

  useEffect(() => {
    if (refresh) kick.current();
  }, [refresh]);

  return <img ref={img} alt="" draggable={false} src={`${ORIGIN}lock/${theme}/still.bmp?${size}`} style={{ ...fill, ...style }} />;
}
