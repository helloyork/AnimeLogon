// Components' glass where the page lays a picture of the components alone over a wallpaper it plays
// itself -- a video, a scene's or a web page's frames: drawn over nothing, the picture's glass (a box
// with a backdrop-filter, a plate blurred like frosted glass) shows nothing of that wallpaper. So the
// native side says where each piece is (app/src/pictures.h Glass) and the page draws it under the
// picture with the browser's own backdrop-filter, over the wallpaper as it plays; the tint over it is
// the picture's. On the logon screen the glass is drawn with the wallpaper under it already.
//
// The layer must not be given an opacity, a filter, a mask or a clip-path, nor be put inside an
// element that has one: that would make it the backdrop root, and the glass would see only what is
// drawn inside it. A transform is fine.
import { useEffect, useState, type CSSProperties } from 'react';
import type { Glass } from './types';

// A length in the picture's pixels as one of the layer's: the layer is a size container as tall as
// the picture is shown.
const unit = (px: number, height: number) => `${((px / height) * 100).toFixed(4)}cqh`;

// The glass's filter with its lengths, written in the picture's pixels, in the layer's.
function filterIn(filter: string, height: number) {
  return filter.replace(/(-?\d+(?:\.\d+)?)px/g, (_, n: string) => unit(Number(n), height));
}

// Each piece of `glass` over a picture `width` x `height` pixels that fills the layer. `fade` gives
// each piece's opacity a share and a transition (a panel coming in or leaving); `style` is the layer's
// own (a transform: it moves with the picture).
export function GlassLayer({ glass, width, height, fade, style }: {
  glass: Glass[]; width: number; height: number;
  fade?: { shown: number; transition?: string };
  style?: CSSProperties;
}) {
  if (!glass.length || !width || !height) return null;
  return (
    <div className="glass-layer" style={style} aria-hidden="true">
      {glass.map((g, k) => {
        const filter = filterIn(g.filter, height);
        return (
          <div key={k} className="glass-piece" style={{
            left: `${((g.left / width) * 100).toFixed(4)}%`,
            top: `${((g.top / height) * 100).toFixed(4)}%`,
            width: `${(((g.right - g.left) / width) * 100).toFixed(4)}%`,
            height: `${(((g.bottom - g.top) / height) * 100).toFixed(4)}%`,
            borderRadius: `${unit(g.rx, height)} / ${unit(g.ry, height)}`,
            transform: g.rotate ? `rotate(${g.rotate}deg)` : undefined,
            backdropFilter: filter,
            opacity: g.opacity * (fade ? fade.shown : 1),
            transition: fade?.transition,
          }} />
        );
      })}
    </div>
  );
}

// The glass a picture's response says it has (host.cpp X-Part-Glass): its size and the pieces.
export interface PictureGlass { width: number; height: number; glass: Glass[] }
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
        if (!r.ok || !alive) return;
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
      {shown.glass && <GlassLayer glass={shown.glass.glass} width={shown.glass.width} height={shown.glass.height} />}
      <img src={shown.url} alt="" draggable={false} />
    </>
  );
}
