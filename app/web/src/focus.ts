// Where a wallpaper lies on a box of the display's shape, as the theme's fit and focal point say: the
// same rule as common/include/animelogon/placement.h, which places every picture the native side
// draws, here for the videos the page plays and for the focal point's marker on the theme page.
import type { CSSProperties } from 'react';
import type { Fit, Focus } from './types';

export const CENTRE: Focus = [0.5, 0.5];

// How far the near edge of a picture `scaled` long lies past the near edge of a box `box` long:
// a picture longer than the box is moved so that the point `focus` of the way along it comes to the
// box's middle, as near as it can without leaving any of the box bare; otherwise it is centred.
export function offset(box: number, scaled: number, focus: number) {
  const centred = (box - scaled) * 0.5;
  if (!(scaled > box) || focus === 0.5) return centred;
  return Math.min(0, Math.max(box - scaled, box * 0.5 - focus * scaled));
}

export interface Placed { left: number; top: number; width: number; height: number }

// A picture `width` x `height` on a box `boxW` x `boxH`: fill covers the box and crops around
// `focus`, fit shows all of it with bars, stretch covers the box whatever its shape.
export function place(width: number, height: number, boxW: number, boxH: number, fit: Fit, focus: Focus = CENTRE): Placed | null {
  if (!(width > 0 && height > 0 && boxW > 0 && boxH > 0)) return null;
  let w = boxW, h = boxH;
  if (fit !== 'stretch') {
    const s = fit === 'fill' ? Math.max(boxW / width, boxH / height) : Math.min(boxW / width, boxH / height);
    w = width * s;
    h = height * s;
  }
  const fill = fit === 'fill';
  return { left: offset(boxW, w, fill ? focus[0] : 0.5), top: offset(boxH, h, fill ? focus[1] : 0.5), width: w, height: h };
}

// The object-position that crops a video with object-fit: cover around `focus`, for an element
// `boxW` x `boxH` showing a video `width` x `height`. Nothing until both sizes are known, or for a
// focal point in the middle, which is where the browser puts it anyway.
export function objectPosition(fit: Fit, focus: Focus, width: number, height: number, boxW: number, boxH: number): CSSProperties {
  if (fit !== 'fill' || (focus[0] === 0.5 && focus[1] === 0.5)) return {};
  const p = place(width, height, boxW, boxH, fit, focus);
  return p ? { objectPosition: `${p.left.toFixed(2)}px ${p.top.toFixed(2)}px` } : {};
}

export const sameFocus = (a: Focus, b: Focus) => Math.abs(a[0] - b[0]) < 0.0005 && Math.abs(a[1] - b[1]) < 0.0005;
export const focusText = (f: Focus) => `${(Math.round(f[0] * 1000) / 1000)},${(Math.round(f[1] * 1000) / 1000)}`;
