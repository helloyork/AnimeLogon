// What a display's shape is called: the nearest of the usual ones, the other way round for an upright display.
export function ratioLabel(w: number, h: number) {
  const known = [[16, 9], [16, 10], [21, 9], [32, 9], [4, 3], [3, 2]], r = Math.max(w, h) / Math.min(w, h);
  const best = known.reduce((a, b) => (Math.abs(b[0] / b[1] - r) < Math.abs(a[0] / a[1] - r) ? b : a));
  return (w < h ? [best[1], best[0]] : best).join(':');
}
