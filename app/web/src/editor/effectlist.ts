// What the effect browser (EffectBrowser.tsx) lists and how it finds and shows each: the groups, the search over
// every language's name, the moving thumbnail's small scene and its moments, and moving between tiles with the keys.
// Nothing here reads the page's state: what is listed and on which picture is given.

/* --- groups --- */
export const GROUPS = ['motion', 'distortion', 'light', 'filter', 'particles', 'camera', 'other'] as const;
export type Group = (typeof GROUPS)[number];

// The group of a built-in effect type; one the browser does not know is among the others.
const GROUP_OF: Record<string, Group> = {
  bend: 'motion', breathe: 'motion', wave: 'motion', jitter: 'motion', pan: 'motion',
  water: 'distortion', rings: 'distortion', flow: 'distortion', haze: 'distortion',
  glow: 'light', rays: 'light', sheen: 'light', flicker: 'light',
  grade: 'filter', tint: 'filter', blur: 'filter', grain: 'filter', split: 'filter',
};
export const groupOf = (type: string): Group => GROUP_OF[type] ?? 'other';

/* --- what a tile shows --- */
export type Values = Record<string, string | number | boolean | null>;
export interface Rises { name: string; amplitude: number; period: number }
// A motion of the camera, as ready.ts makes them.
export interface CameraMotion {
  kind: string;
  property: string;
  amplitude?: number;
  period?: number;
  duration?: number;
  repeat?: string;
  keys?: { at: number; value: number; ease?: string }[];
}
export type Shows =
  | { effect: { type: string; values: Values; rises?: Rises } }
  | { particles: { preset: string; values: Values; sprite?: boolean } }
  | { camera: CameraMotion[] };

export interface Entry {
  id: string;        // what it is added as: a ready-made effect's name, an effect's type, a particles' kind, "camera"
  group: Group;
  names: string[];   // what it is called, in every language, then its id and type
  shows: Shows;
}

// Whether `entry` is found by what is typed: any of its names, without regard to case or width, containing it;
// several words, each.
export function matches(entry: Entry, query: string): boolean {
  const words = fold(query).split(/\s+/).filter(Boolean);
  if (!words.length) return true;
  const names = entry.names.map(fold);
  return words.every(w => names.some(n => n.includes(w)));
}
// Full-width letters as the narrow ones, lower case.
const fold = (text: string) => text.normalize('NFKC').toLowerCase().trim();

/* --- the picture a tile shows it on --- */
// The picture of the layer it would go on, or the background's: the name of its pixels (empty for the picture the
// project was made from, while that is not yet a scene), whether it fills the stage, and with a fill instead, what
// the fill is.
export interface Under {
  pixels: string;
  full: boolean;
  fill?: Values;
  focus: [number, number];  // the point that stays in view as the picture is drawn nearer
}

// A frame of a tile, in pixels, and the stage of its scene in points: of the shape of the tiles, and as large as a
// project's stage most often is.
export const THUMB = { width: 224, height: 140 } as const;
const STAGE = { width: 1728, height: 1080 } as const;
// How much nearer than the whole picture a moving effect is shown, so that what moves by a few points on the lock
// screen moves visibly in a tile some 130 points across.
const NEARER: Partial<Record<Group, number>> = { motion: 2.2, distortion: 1.8 };

const escape = (v: string) => v.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
const NAME = /^[a-z][a-z0-9-]*$/;
function attributes(values: Values): string {
  return Object.entries(values)
    .filter(([k, v]) => v !== null && v !== undefined && NAME.test(k))
    .map(([k, v]) => ` ${k}="${escape(String(v))}"`)
    .join('');
}
const num = (v: Values[string] | undefined, otherwise: number) => {
  const n = typeof v === 'number' ? v : typeof v === 'string' ? parseFloat(v) : NaN;
  return Number.isFinite(n) && n > 0 ? n : otherwise;
};

// The picture over the whole stage, as near as `nearer` about its focus.
function picture(under: Under, nearer: number): string {
  const [fx, fy] = under.focus.map(v => Math.min(1, Math.max(0, v)).toFixed(3));
  const near = nearer > 1 ? ` scale="${nearer}" pivot="${fx} ${fy}"` : '';
  if (under.fill) return `<fill id="layer" full="true"${attributes(under.fill)}${near}`;
  // A layer of its own place is shown whole, over the dark of a tile; the background as the stage has it.
  return `<layer id="layer" source="picture" full="true" fit="${under.full ? 'cover' : 'contain'}"${near}`;
}

// The scene of a tile: the picture with what the entry adds to it.
export function thumbDocument(entry: Entry, under: Under): string {
  const s = entry.shows;
  let assets = under.fill ? '' : '<image id="picture" file="pictures/picture.png"/>', body: string;
  const back = '<fill full="true" color="#1C1C21" depth="0"/>';
  if ('effect' in s) {
    const { type, values, rises } = s.effect;
    // A layer of its own place, shown whole, is nearer already.
    const nearer = NEARER[entry.group] ?? 1, open = picture(under, under.full ? nearer : Math.sqrt(nearer));
    const wave = rises ? `<wave property="fx.${rises.name}" amplitude="${rises.amplitude}" period="${rises.period}"/>` : '';
    body = `${open}><effect id="fx" type="${escape(type)}"${attributes(values)}/>${wave}${under.fill ? '</fill>' : '</layer>'}`;
  } else if ('particles' in s) {
    const { preset, values, sprite } = s.particles;
    if (sprite) assets += '<image id="sprite" file="pictures/sprite.png"/>';
    body = `${picture(under, 1)}/><particles preset="${escape(preset)}"${attributes(values)}${sprite ? ' source="sprite"' : ''}/>`;
  } else {
    const motions = s.camera.map(m => {
      if (m.kind === 'keys') {
        const keys = (m.keys ?? []).map(k => `<key at="${k.at}" value="${k.value}"${k.ease ? ` ease="${escape(k.ease)}"` : ''}/>`).join('');
        return `<keys property="${escape(m.property)}"${m.duration ? ` duration="${m.duration}"` : ''}${m.repeat ? ` repeat="${escape(m.repeat)}"` : ''}>${keys}</keys>`;
      }
      return `<${m.kind === 'wander' ? 'wander' : 'wave'} property="${escape(m.property)}" amplitude="${m.amplitude ?? 0}" period="${m.period ?? 1}"/>`;
    });
    body = `<camera>${motions.join('')}</camera>${picture(under, 1)}/>`;
  }
  // Particles are sized in points of the stage, which a tile shows eight times smaller: on a stage a quarter as large
  // they are seen as on a display, and as many of them in sight.
  const stage = 'particles' in s ? { width: STAGE.width / 4, height: STAGE.height / 4 } : STAGE;
  return `<scene format="3" name="thumbnail" width="${stage.width}" height="${stage.height}"><assets>${assets}</assets>${back}${body}</scene>`;
}
// The stage the camera's motions are made for.
export const thumbStage = () => ({ ...STAGE });

// Where a background is shown nearer: of a few points, the one whose part of it the layers over it cover least, so
// that a tile shows the background rather than what was filled in behind a figure cut out of it; the focus where
// none is covered more than another. `over` are the boxes of those layers, in fractions of the stage.
export function openPart(over: { x: number; y: number; width: number; height: number }[], nearer: number, focus: [number, number]): [number, number] {
  // Made larger about a point, a picture keeps that point where it was: what is seen of it is from p (1 - 1/n) on.
  const seen = (p: number) => [p * (1 - 1 / nearer), p * (1 - 1 / nearer) + 1 / nearer];
  const covered = ([px, py]: [number, number]) => over.reduce((sum, b) => {
    const [x0, x1] = seen(px), [y0, y1] = seen(py);
    const w = Math.max(0, Math.min(x1, b.x + b.width) - Math.max(x0, b.x)), h = Math.max(0, Math.min(y1, b.y + b.height) - Math.max(y0, b.y));
    return sum + w * h;
  }, 0);
  const points: [number, number][] = [focus, [0.5, 0.5], [0.2, 0.2], [0.8, 0.2], [0.2, 0.8], [0.8, 0.8], [0.5, 0.2], [0.5, 0.8], [0.2, 0.5], [0.8, 0.5]];
  let best = points[0], least = covered(best);
  for (const p of points.slice(1)) {
    const c = covered(p);
    if (c < least - 1e-6) [best, least] = [p, c];
  }
  return best;
}

// When a tile's frames are: `frames` moments `step` seconds apart from `from`, played over `play` seconds over and
// over. A motion that repeats is shown once round, so that the loop has no seam; light that does not move, once.
export interface Timing { from: number; step: number; frames: number; play: number }
const MOST_FRAMES = 24, RATE = 8;
// Seconds for one round of what moves; 0 for nothing that moves.
function round(shows: Shows): number {
  if ('particles' in shows) return 3;
  if ('camera' in shows) return Math.max(1, ...shows.camera.map(m => m.duration ?? m.period ?? 0));
  const { type, values, rises } = shows.effect;
  switch (type) {
    case 'bend': return num(values.period, 3);
    case 'breathe': return num(values.period, 4);
    case 'wave': return num(values.period, 2);
    case 'sheen': return num(values.period, 4);
    case 'rings': return 2 / num(values.speed, 1);
    case 'flow': case 'pan': case 'haze': case 'water': case 'flicker': return 3;
    case 'jitter': return 2;
    case 'grain': return 1;
  }
  return rises ? rises.period : 0;
}
export function thumbTiming(shows: Shows): Timing {
  const span = Math.min(round(shows), 60);
  if (!span) return { from: 0, step: 0, frames: 1, play: 0 };
  // A long round is played faster: a tile is looked at for a moment.
  const play = Math.min(span, 4), frames = Math.max(2, Math.min(MOST_FRAMES, Math.round(play * RATE)));
  return { from: 0, step: span / frames, frames, play };
}

// A short name of what a tile's thumbnail is made of: the same while its picture and scene are, another when either
// changes.
export function thumbKey(entry: Entry, under: Under, document: string, timing: Timing): string {
  const text = [under.pixels, THUMB.width, THUMB.height, document, timing.from, timing.step, timing.frames].join('|');
  // Two FNV-1a hashes, one of them of the text backwards.
  let a = 0x811c9dc5, b = 0x811c9dc5;
  for (let i = 0; i < text.length; i++) {
    a = Math.imul(a ^ text.charCodeAt(i), 0x01000193);
    b = Math.imul(b ^ text.charCodeAt(text.length - 1 - i), 0x01000193);
  }
  const hex = (n: number) => (n >>> 0).toString(16).padStart(8, '0');
  return `${entry.id.replace(/[^a-zA-Z0-9-]/g, '-').slice(0, 40)}-${hex(a)}${hex(b)}`;
}

/* --- the keys --- */
export interface Box { left: number; top: number; width: number; height: number }
// The tile an arrow key goes to from tile `from` among `boxes`, as they are laid out: the nearest the way the key
// points, in the next row up or down or the next along; `from` itself where there is none. Home and End go to the
// first and the last.
export function stepTo(boxes: Box[], from: number, key: string): number {
  const at = boxes[from];
  if (!at) return from;
  if (key === 'Home') return 0;
  if (key === 'End') return boxes.length - 1;
  const mid = (b: Box) => ({ x: b.left + b.width / 2, y: b.top + b.height / 2 });
  const here = mid(at);
  let best = from, bestScore = Infinity;
  boxes.forEach((b, i) => {
    if (i === from) return;
    const p = mid(b), dx = p.x - here.x, dy = p.y - here.y;
    const along = key === 'ArrowRight' ? dx : key === 'ArrowLeft' ? -dx : key === 'ArrowDown' ? dy : key === 'ArrowUp' ? -dy : 0;
    const across = key === 'ArrowRight' || key === 'ArrowLeft' ? Math.abs(dy) : Math.abs(dx);
    if (along <= 1) return;
    // Left and right stay in the row, then wrap to the next one; up and down keep the column as near as there is.
    const score = key === 'ArrowRight' || key === 'ArrowLeft' ? (across < at.height / 2 ? along : 1e6 + across * 1000 + along) : along * 1000 + across;
    if (score < bestScore) [best, bestScore] = [i, score];
  });
  // Past the end of a row, on to the start of the next (or the end of the one before).
  if (best === from && (key === 'ArrowRight' || key === 'ArrowLeft')) return Math.min(boxes.length - 1, Math.max(0, from + (key === 'ArrowRight' ? 1 : -1)));
  return best;
}
