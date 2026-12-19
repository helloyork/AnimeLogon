// Components' glass where the page lays a picture of the components alone over a wallpaper it plays
// itself -- a video, a scene's or a web page's frames: drawn over nothing, the picture's glass (a box
// with a backdrop-filter, a plate blurred like frosted glass) shows nothing of that wallpaper. So the
// native side says where each piece is (app/src/pictures.h Glass) and the page draws it under the
// picture with the browser's own backdrop-filter, over the wallpaper as it plays; the tint over it is
// the picture's. On the logon screen the glass is drawn with the wallpaper under it already.
//
// The layer must not be given an opacity, a filter, a mask or a clip-path, nor be put inside an
// element that has one: that would make it the backdrop root, and the glass would see only what is
// drawn inside it. A transform is fine, and so is a mask on a piece itself: the theme's layers over its
// component cover it so (covers.tsx).
import { useEffect, useId, useLayoutEffect, useMemo, useRef, useState, type CSSProperties } from 'react';
import { bevelMap } from './bevel';
import { useCover, type Covers } from './covers';
import { discard } from './native';
import { cssTilt, seen } from './tilt';
import type { Glass } from './types';

// A length in the picture's pixels as one of the layer's: the layer is a size container as tall as
// the picture is shown.
const unit = (px: number, height: number) => `${((px / height) * 100).toFixed(4)}cqh`;

// The glass's filter with its lengths, written in the picture's pixels, in the layer's.
function filterIn(filter: string, height: number) {
  return filter.replace(/(-?\d+(?:\.\d+)?)px/g, (_, n: string) => unit(Number(n), height));
}

// How a piece is turned and, in a tilted panel, seen: about its own middle, with lengths of the layer's.
function placeOf(g: Glass, height: number) {
  const turn = g.rotate ? `rotate(${g.rotate}deg)` : '';
  if (!g.tilt) return turn || undefined;
  const [a, b, d, e, gx, gy, mx, my, sx, sy] = g.tilt, px = (g.left + g.right) / 2, py = (g.top + g.bottom) / 2;
  const move = (dx: number, dy: number) => `translate(${unit(dx, height)}, ${unit(dy, height)})`;
  return `${move(mx + sx - px, my + sy - py)} ${cssTilt({ a, b, d, e, g: gx, h: gy }, v => unit(v, height))} ${move(px - mx, py - my)} ${turn}`;
}

// Each piece of `glass` over a picture `width` x `height` pixels that fills the layer. `fade` gives
// each piece's opacity a share and a transition (a panel coming in or leaving); `style` is the layer's
// own (a transform: it moves with the picture). `covers` covers the pieces of the components it names; as
// what covers them stays in its place while the layer moves, `back` is the transform that takes the layer's
// back, in the picture's pixels, with the transition it has.
export function GlassLayer({ glass, width, height, fade, style, covers, back }: {
  glass: Glass[]; width: number; height: number;
  fade?: { shown: number; transition?: string };
  style?: CSSProperties;
  covers?: Covers;
  back?: CSSProperties;
}) {
  if (!glass.length || !width || !height) return null;
  return (
    <div className="glass-layer" style={style} aria-hidden="true">
      {glass.map((g, k) => {
        const piece: CSSProperties = {
          left: `${((g.left / width) * 100).toFixed(4)}%`,
          top: `${((g.top / height) * 100).toFixed(4)}%`,
          width: `${(((g.right - g.left) / width) * 100).toFixed(4)}%`,
          height: `${(((g.bottom - g.top) / height) * 100).toFixed(4)}%`,
          borderRadius: `${unit(g.rx, height)} / ${unit(g.ry, height)}`,
          transform: placeOf(g, height),
          backdropFilter: filterIn(g.filter, height),
          opacity: g.opacity * (fade ? fade.shown : 1),
          transition: fade?.transition,
        };
        const by = covers?.[g.instance];
        return by ? <CoveredPiece key={k} g={g} width={width} height={height} style={piece} by={by} back={back} /> : <Piece key={k} g={g} style={piece} />;
      })}
    </div>
  );
}

const Piece = ({ g, style }: { g: Glass; style: CSSProperties }) =>
  g.lens ? <BentPiece g={g} lens={g.lens} style={style} /> : <div className="glass-piece" style={style} />;

// A piece with a bevel, which bends what is under it as the logon screen's does (render/shaders/lens.hlsl): its
// backdrop, once filtered, is moved by a map of how far each of its pixels is bent, each colour by a little more
// or less. An SVG filter's lengths are the page's, so the piece is measured as it is shown.
function BentPiece({ g, lens: [bevel, bend, split], style }: { g: Glass; lens: [number, number, number]; style: CSSProperties }) {
  const piece = useRef<HTMLDivElement>(null);
  const [size, setSize] = useState<{ w: number; h: number } | null>(null);
  useLayoutEffect(() => {
    const el = piece.current;
    if (!el) return;
    const measure = () => setSize(s => (s && s.w === el.clientWidth && s.h === el.clientHeight ? s : { w: el.clientWidth, h: el.clientHeight }));
    measure();
    const seen = new ResizeObserver(measure);
    seen.observe(el);
    return () => seen.disconnect();
  }, []);
  const w = g.right - g.left, h = g.bottom - g.top, r = Math.min(g.rx, g.ry);
  const map = useMemo(() => bevelMap(w, h, r, bevel), [w, h, r, bevel]);
  const far = size && h > 0 ? (2 * bend * size.h) / h : 0;
  // A filter that changed is only sure to be drawn anew under another name.
  const own = 'bevel' + useId().replace(/[^\w-]/g, '-');
  const id = `${own}-${[w, h, r, bevel, far, split].map(n => Math.round(n * 100)).join('-')}`;
  const bent = (share: number, channel: number, name: string) => (
    <>
      <feDisplacementMap in="SourceGraphic" in2="map" scale={far * share} xChannelSelector="R" yChannelSelector="G" result={name + 'moved'} />
      <feColorMatrix in={name + 'moved'} result={name} values={[0, 1, 2].map(row => [0, 1, 2].map(c => (c === row && c === channel ? 1 : 0)).join(' ') + ' 0 0').join(' ') + ' 0 0 0 1 0'} />
    </>
  );
  return (
    <>
      {size && map && far > 0 && (
        <svg className="glass-cover">
          <filter id={id} x="0" y="0" width={size.w} height={size.h} filterUnits="userSpaceOnUse" primitiveUnits="userSpaceOnUse" colorInterpolationFilters="sRGB">
            <feImage href={map} x="0" y="0" width={size.w} height={size.h} preserveAspectRatio="none" result="map" />
            {bent(1 + split, 0, 'red')}
            {bent(1, 1, 'green')}
            {bent(1 - split, 2, 'blue')}
            <feBlend in="red" in2="green" mode="screen" result="both" />
            <feBlend in="both" in2="blue" mode="screen" />
          </filter>
        </svg>
      )}
      <div ref={piece} className="glass-piece" style={size && map && far > 0 ? { ...style, backdropFilter: `${style.backdropFilter ?? ''} url(#${id})`.trim() } : style} />
    </>
  );
}

// A piece of glass under layers. Its mask's units are the piece's own box, so what covers the picture is
// brought there from the picture's pixels: out of the piece's place and turn, and back from where the layer
// has been moved to.
function CoveredPiece({ g, width, height, style, by, back }: { g: Glass; width: number; height: number; style: CSSProperties; by: string; back?: CSSProperties }) {
  const cover = useCover(by);
  const id = 'glass' + useId().replace(/[^\w-]/g, '-');
  const w = g.right - g.left, h = g.bottom - g.top;
  if (w <= 0 || h <= 0) return null;
  if (!cover) return <Piece g={g} style={cover === null ? { ...style, visibility: 'hidden' } : style} />;
  const box = seenPlane(g).translate(g.left + w / 2, g.top + h / 2).rotate(g.rotate ?? 0).translate(-w / 2, -h / 2).scale(w, h).inverse();
  return (
    <>
      <Piece g={g} style={{ ...style, mask: `url(#${id})` }} />
      <svg className="glass-cover">
        <mask id={id} x="0" y="0" width="1" height="1" maskContentUnits="objectBoundingBox" style={{ maskType: 'alpha' }}>
          <g transform={`matrix(${box.a} ${box.b} ${box.c} ${box.d} ${box.e} ${box.f})`}>
            <g style={back}>
              <use href={`#${cover.image}`} transform={`scale(${width} ${height})`} />
            </g>
          </g>
        </mask>
      </svg>
    </>
  );
}

// The plane a tilted piece is seen on, in the picture's pixels, as near as a transform without perspective
// comes, which is all a mask takes: right at the piece's middle, so that what covers a steeply tilted piece is a
// little off towards its sides. The logon screen draws it exactly.
function seenPlane(g: Glass) {
  if (!g.tilt) return new DOMMatrix();
  const [pa, pb, pd, pe, pg, ph, mx, my, sx, sy] = g.tilt, t = { a: pa, b: pb, d: pd, e: pe, g: pg, h: ph }, cx = (g.left + g.right) / 2 - mx, cy = (g.top + g.bottom) / 2 - my;
  const at = seen(t, { x: cx, y: cy }), right = seen(t, { x: cx + 1, y: cy }), down = seen(t, { x: cx, y: cy + 1 });
  const a = right.x - at.x, b = right.y - at.y, c = down.x - at.x, d = down.y - at.y;
  return new DOMMatrix([a, b, c, d, mx + sx + at.x - a * (cx + mx) - c * (cy + my), my + sy + at.y - b * (cx + mx) - d * (cy + my)]);
}

// The glass a picture's response says it has (host.cpp X-Part-Glass): its size and the pieces, and what
// covers them, where the picture is of several components.
export interface PictureGlass { width: number; height: number; glass: Glass[]; covers?: Covers }
export function glassOf(r: Response): PictureGlass | null {
  const text = r.headers.get('X-Part-Glass');
  if (!text) return null;
  try {
    const g = JSON.parse(text) as PictureGlass;
    return g.width > 0 && g.height > 0 && Array.isArray(g.glass) && g.glass.length ? g : null;
  } catch {
    return null;
  }
}

// A picture of components alone (a theme library card's, over its wallpaper playing) with its glass
// under it, fetched so that its glass can be read; the picture shown stays until the next is decoded.
export function LayerPicture({ url }: { url: string }) {
  const [shown, setShown] = useState<{ url: string; glass: PictureGlass | null } | null>(null);
  useEffect(() => {
    let alive = true, made = '';
    (async () => {
      try {
        const r = await fetch(url, { cache: 'no-store' });
        if (!r.ok || !alive) return discard(r);
        const glass = glassOf(r);
        made = URL.createObjectURL(await r.blob());
        const img = new Image();
        img.src = made;
        await img.decode().catch(() => {});
        if (!alive) return URL.revokeObjectURL(made);
        setShown({ url: made, glass });
      } catch {
        // Not drawn: nothing over the wallpaper, as when components are off.
      }
    })();
    return () => { alive = false; };
  }, [url]);
  // The picture replaced (or the last, once gone) is let go once the next is shown.
  useEffect(() => () => { if (shown) URL.revokeObjectURL(shown.url); }, [shown]);
  if (!shown) return null;
  return (
    <>
      {shown.glass && <GlassLayer glass={shown.glass.glass} width={shown.glass.width} height={shown.glass.height} covers={shown.glass.covers} />}
      <img src={shown.url} alt="" draggable={false} />
    </>
  );
}
