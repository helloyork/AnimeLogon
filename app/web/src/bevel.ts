// How a bevel bends what is under a piece of glass (glass.tsx), as a picture for an SVG filter to move it by.

// How much of the most it is bent each point of a w x h piece is, towards its inside along x and y, from -1 to 1:
// none where the bevel, `width` wide, ends, and all of it at the edge. Round corners of `radius`. The same as
// render/shaders/lens.hlsl works out, so that the page's glass looks as the logon screen's does.
export function bendAt(x: number, y: number, w: number, h: number, radius: number, width: number): [number, number] {
  const least = Math.min(w, h) / 2;
  // Round a corner tighter than the bevel is wide, the bevel follows a curve as wide as itself.
  const r = Math.min(Math.max(radius, Math.min(width, least)), least);
  const px = x - w / 2, py = y - h / 2;
  const qx = Math.abs(px) - w / 2 + r, qy = Math.abs(py) - h / 2 + r;
  const cx = Math.max(qx, 0), cy = Math.max(qy, 0), far = Math.hypot(cx, cy);
  const depth = r - far - Math.min(Math.max(qx, qy), 0);
  const t = Math.min(Math.max(depth / width, 0), 1);
  const bent = (1 - t * t * (3 - 2 * t)) ** 1.6;
  const [ox, oy] = far > 0 ? [cx / far, cy / far] : qx > qy ? [1, 0] : [0, 1];
  return [-ox * Math.sign(px || 1) * bent, -oy * Math.sign(py || 1) * bent];
}

// The pictures made last, by what they are of: a piece keeps its shape while it moves and while the wallpaper
// under it plays.
const made = new Map<string, string>();
const KEPT = 24;

// That bend as a picture, red along x and green along y, with no bend at their middle: what an
// feDisplacementMap's scale multiplies is half of it either way. At most MOST pixels long, which is fine enough
// for a bend that changes smoothly; null where there is no canvas to draw it.
const MOST = 480;
export function bevelMap(w: number, h: number, radius: number, width: number): string | null {
  if (!(w >= 1 && h >= 1 && width > 0)) return null;
  const key = [w, h, radius, width].map(n => n.toFixed(1)).join(' ');
  const had = made.get(key);
  if (had) return had;
  const by = Math.min(1, MOST / Math.max(w, h)), cols = Math.max(1, Math.round(w * by)), rows = Math.max(1, Math.round(h * by));
  const canvas = document.createElement('canvas');
  canvas.width = cols, canvas.height = rows;
  const context = canvas.getContext('2d');
  if (!context) return null;
  const image = context.createImageData(cols, rows);
  for (let j = 0, k = 0; j < rows; ++j)
    for (let i = 0; i < cols; ++i, k += 4) {
      const [x, y] = bendAt(((i + 0.5) * w) / cols, ((j + 0.5) * h) / rows, w, h, radius, width);
      image.data[k] = Math.round((x / 2 + 0.5) * 255), image.data[k + 1] = Math.round((y / 2 + 0.5) * 255);
      image.data[k + 2] = 128, image.data[k + 3] = 255;
    }
  context.putImageData(image, 0, 0);
  const url = canvas.toDataURL();
  if (made.size >= KEPT) made.delete(made.keys().next().value!);
  made.set(key, url);
  return url;
}
