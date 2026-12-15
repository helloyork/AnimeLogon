// The shapes the lock screen can be previewed at.
export const SHAPES = [[16, 9], [16, 10], [21, 9], [32, 9], [4, 3], [9, 16]];
// The pixels a screen of another shape, `aspect` times as wide as it is high, is drawn with, shown whole on one of
// `width` x `height`.
export function fitted(aspect: number, width: number, height: number): [number, number] {
  const w = Math.min(2560, Math.round(Math.min(width, height * aspect)));
  return [w, Math.round(w / aspect)];
}
// What a display's shape is called: the nearest of the usual ones, the other way round for an upright display.
export function ratioLabel(w: number, h: number) {
  const known = [[16, 9], [16, 10], [21, 9], [32, 9], [4, 3], [3, 2], [5, 4]], r = Math.max(w, h) / Math.min(w, h);
  const best = known.reduce((a, b) => (Math.abs(b[0] / b[1] - r) < Math.abs(a[0] / a[1] - r) ? b : a));
  return (w < h ? [best[1], best[0]] : best).join(':');
}
