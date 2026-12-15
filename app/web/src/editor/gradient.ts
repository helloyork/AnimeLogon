// Colours along a line, stored as "#RRGGBB[AA] P%, ..." (skin::ParseStops): one to eight, in order of
// place, mixed between their places. One colour is a plain colour.
//
// Bands are the same thing with neighbours that meet at one place, "#A 50%, #B 50%": each colour is
// itself from one edge to the next, with nothing mixed between them.
export interface Stop { at: number; color: string }
// A colour and where it ends, in percent; the first begins at 0 and the last ends at 100.
export interface Band { color: string; to: number }
export const MAX_STOPS = 8;
// Each edge between two of them takes a stop of either colour.
export const MAX_BANDS = MAX_STOPS / 2 + 1;

export function parseStops(text: string): Stop[] {
  const out: Stop[] = [];
  for (const part of String(text).split(',')) {
    const m = /^\s*(#[0-9a-f]{6}(?:[0-9a-f]{2})?)\s+(\d+(?:\.\d+)?)%\s*$/i.exec(part);
    if (!m || +m[2] > 100) return [{ at: 0, color: '#FFFFFF' }];
    out.push({ at: +m[2], color: m[1].toUpperCase() });
  }
  return out.sort((a, b) => a.at - b.at);
}
export const formatStops = (stops: Stop[]) => stops.map(s => `${s.color} ${+s.at.toFixed(1)}%`).join(', ');
// As CSS draws it.
export const cssGradient = (stops: Stop[]) =>
  stops.length === 1 ? stops[0].color : `linear-gradient(to right, ${stops.map(s => `${s.color} ${s.at}%`).join(', ')})`;

const channels = (hex: string) => [1, 3, 5, 7].map(i => (i < hex.length ? parseInt(hex.slice(i, i + 2), 16) : 255));
// `f` of the way from one colour to another.
export function between(a: string, b: string, f: number): string {
  const ca = channels(a), cb = channels(b), mixed = ca.map((c, k) => Math.round(c + (cb[k] - c) * f));
  const hex = (x: number) => x.toString(16).padStart(2, '0').toUpperCase();
  return '#' + mixed.slice(0, 3).map(hex).join('') + (mixed[3] < 255 ? hex(mixed[3]) : '');
}
// The colour the gradient has at `at`, so a stop added there leaves the gradient as it was.
export function colorAt(stops: Stop[], at: number): string {
  const i = stops.findIndex(s => s.at >= at);
  if (i <= 0) return stops[i < 0 ? stops.length - 1 : 0].color;
  const a = stops[i - 1], b = stops[i];
  return between(a.color, b.color, b.at > a.at ? (at - a.at) / (b.at - a.at) : 0);
}

// The bands that stops make, or null when some colours are mixed. A stop of the same colour as the one
// before it changes nothing, as at the ends of "#A 0%, #A 50%, #B 50%, #B 100%".
export function bandsOf(stops: Stop[]): Band[] | null {
  const out: Band[] = [];
  for (let i = 1; i < stops.length; i++) {
    const a = stops[i - 1], b = stops[i];
    if (a.at === b.at) out.push({ color: a.color, to: a.at });
    else if (a.color !== b.color) return null;
  }
  return out.length ? [...out, { color: stops[stops.length - 1].color, to: 100 }] : null;
}
export const stopsOf = (bands: Band[]): Stop[] =>
  bands.slice(1).flatMap((b, i) => [{ at: bands[i].to, color: bands[i].color }, { at: bands[i].to, color: b.color }]);

// A gradient's colours as bands as wide as each other: those of its stops, or as many as there can be
// taken from along it; of one colour, that and a shade of it.
export function toBands(stops: Stop[]): Band[] {
  let colors = stops.map(s => s.color).filter((c, i, all) => c !== all[i - 1]);
  if (colors.length < 2) {
    const [r, g, b] = channels(colors[0]), bright = (0.299 * r + 0.587 * g + 0.114 * b) / 255 > 0.4;
    colors = [colors[0], between(colors[0], (bright ? '#000000' : '#FFFFFF') + colors[0].slice(7), 0.4)];
  } else if (colors.length > MAX_BANDS) {
    const from = stops[0].at, over = stops[stops.length - 1].at - from;
    colors = Array.from({ length: MAX_BANDS }, (_, i) => colorAt(stops, from + (over * i) / (MAX_BANDS - 1)));
  }
  return colors.map((color, i) => ({ color, to: Math.round((100 * (i + 1)) / colors.length) }));
}
// Bands' colours as a gradient, as far apart as each other.
export const toGradient = (bands: Band[]): Stop[] => bands.map((b, i) => ({ color: b.color, at: Math.round((100 * i) / Math.max(1, bands.length - 1)) }));

// Where band `i` begins, and the furthest its end can go either way, each band keeping a percent.
export const startOf = (bands: Band[], i: number) => (i ? bands[i - 1].to : 0);
export const reachOf = (bands: Band[], i: number): [number, number] => [startOf(bands, i) + 1, bands[i + 1].to - 1];
export function moveEdge<B extends Band>(bands: B[], i: number, at: number): B[] {
  const [low, high] = reachOf(bands, i), to = Math.min(high, Math.max(low, at));
  return bands.map((b, k) => (k === i ? { ...b, to } : b));
}
// A band's width, taken from or given to the one after it; the last one's, the one before.
export const widthOf = (bands: Band[], i: number) => bands[i].to - startOf(bands, i);
export const widest = (bands: Band[], i: number) => (i < bands.length - 1 ? reachOf(bands, i)[1] - startOf(bands, i) : 100 - reachOf(bands, i - 1)[0]);
export const widen = <B extends Band>(bands: B[], i: number, width: number): B[] =>
  i < bands.length - 1 ? moveEdge(bands, i, startOf(bands, i) + width) : moveEdge(bands, i - 1, 100 - width);
// A new band in the second half of band `i`, of a colour between its neighbours'. Of one too narrow to
// halve, the widest one's half. Returns the new band's index too.
export function split(bands: Band[], i: number): [Band[], number] {
  if (widthOf(bands, i) < 2) i = bands.reduce((best, _, k) => (widthOf(bands, k) > widthOf(bands, best) ? k : best), 0);
  const b = bands[i], other = bands[i + 1] ?? bands[i - 1] ?? b;
  const half = Math.round(startOf(bands, i) + widthOf(bands, i) / 2);
  return [[...bands.slice(0, i), { ...b, to: half }, { color: between(b.color, other.color, 0.5), to: b.to }, ...bands.slice(i + 1)], i + 1];
}
// Without band `i`: the one before it takes its place, or the one after the first.
export const without = <B extends Band>(bands: B[], i: number): B[] =>
  bands.map((b, k) => (k === i - 1 ? { ...b, to: bands[i].to } : b)).filter((_, k) => k !== i);
