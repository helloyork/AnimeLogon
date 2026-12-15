// What "+" adds that is ready to use: effects and particles with values chosen by looking at them, over the part
// of the picture they are most often for. Each is made of the same effects the person can add and change one by
// one (the strengths they are offered in: strengths.ts).
import { ORIGIN } from '../native';
import { getState } from '../store';
import { effectInfo, findLayer, groundOf, nextId, theCatalog, type Edit, type Values } from './scene';
import type { Key } from '../i18n';
import type { Shows } from './effectlist';
import { dressed, fitted, motionEdits } from './presetapply';
import { drawPetal } from './wornpictures';
import type { OwnPreset, ProjectScene, SceneLayer, Worn } from '../types';

// The size of a mask over a layer: its picture's, so that painting on it reaches every pixel, or the stage's.
export function maskSize(layer: SceneLayer, s: ProjectScene): { width: number; height: number } {
  const picture = layer.kind === 'layer' ? s.assets.find(a => a.id === layer.attributes.source) : undefined;
  return picture?.width ? { width: picture.width, height: picture.height } : { width: Math.min(8192, Math.round(s.width)), height: Math.min(8192, Math.round(s.height)) };
}
export const AREAS = ['upper', 'lower', 'left', 'right', 'middle'] as const;
export type Area = (typeof AREAS)[number];

export interface Ready {
  name: string;
  label: Key;
  icon: string;  // the effect or the particles it is shown as
  // What it does to `layer`; with `select`, which of what it made is selected: a layer's or an effect's id. `found`
  // is what `look` found in the layer's picture first.
  make(s: ProjectScene, layer: SceneLayer, found?: Values): { edits: Edit[]; layer?: string; effect?: string };
  // What is looked for in the layer's picture before it is made: where the light is.
  look?(s: ProjectScene, layer: SceneLayer): Promise<Values>;
  // Its area is painted by the author before it does anything: it is made over none, and the brush is taken.
  paints?: Key;
  // What it adds, for the effect browser's thumbnail of it (effectlist.ts): over the whole picture, whatever area
  // it is made over.
  shows: Shows;
}

// One effect with its values, over an area (the four at a side from `edge` percent on, or `none` until it is painted),
// and what moves them: light does not move by itself. What it is made of is nobody else's to know: the list, the panel
// and the theme's file go by its name, which begins the effect's id.
interface Made { type: string; values: Values; area?: Area | 'none'; edge?: number; rises?: { name: string; amplitude: number; period: number }; look?: Ready['look']; paints?: Key }
const on = (name: string, label: Key, { type, values, area, edge, rises, look, paints }: Made): Ready => ({
  name, label, icon: type, look, paints, shows: { effect: { type, values, rises } },
  make: (s, layer, found) => {
    const id = nextId(name, s), edits: Edit[] = [{ do: 'effectAdd', id: layer.id, type, values: { ...values, ...found }, as: name }];
    if (area === 'none') edits.push({ do: 'maskAdd', id, fill: 0, ...maskSize(layer, s) });
    else if (area) edits.push({ do: 'maskAdd', id, area, ...(edge === undefined ? {} : { edge }), ...maskSize(layer, s) });
    if (rises) edits.push({ do: 'motionAdd', id: layer.id, motion: { kind: 'wave', property: `${id}.${rises.name}`, amplitude: rises.amplitude, period: rises.period } });
    return { edits, effect: id };
  },
});
// Any other effect, with what is seen on a whole picture without spoiling it: the format's own defaults are for
// smaller layers, or do nothing yet.
const STARTS: Record<string, Values> = {
  wave: { amplitude: 0.003, length: 0.12, period: 2.4 },
  rings: { amplitude: 0.003, length: 0.06, speed: 0.8 },
  pan: { 'speed-x': 0.02 },
  jitter: { amount: 0.003 },
  tint: { color: '#FFB27A', amount: 0.35 },
  blur: { radius: 0.004 },
  grain: { amount: 0.06 },
};
export const plain = (type: string) => on(type, 'add.effect', { type, values: STARTS[type] ?? {} });

// Where a layer's picture is brightest, as a place in its box ("0.42 0.18"): the middle of the brightest part of it
// some tenth of its size across, so that a light comes from the sun or the lamp rather than one white pixel. Nothing
// when it cannot be read.
export async function brightest(s: ProjectScene, layer: SceneLayer): Promise<Values> {
  const asset = layer.kind === 'layer' ? s.assets.find(a => a.id === layer.attributes.source) : undefined;
  if (!asset?.pixels) return {};
  const picture = new Image();
  picture.src = `${ORIGIN}pixels/${asset.pixels}.png`;
  try { await picture.decode(); } catch { return {}; }
  const side = 64, w = Math.max(1, Math.round(side * Math.min(1, picture.width / picture.height))), h = Math.max(1, Math.round(side * Math.min(1, picture.height / picture.width)));
  const canvas = document.createElement('canvas');
  canvas.width = w;
  canvas.height = h;
  const g = canvas.getContext('2d', { willReadFrequently: true });
  if (!g) return {};
  g.drawImage(picture, 0, 0, w, h);
  const px = g.getImageData(0, 0, w, h).data, light = new Float32Array(w * h);
  // What is not there gives no light.
  for (let i = 0; i < w * h; i++) light[i] = ((0.2126 * px[i * 4] + 0.7152 * px[i * 4 + 1] + 0.0722 * px[i * 4 + 2]) * px[i * 4 + 3]) / 255;
  const r = Math.max(1, Math.round(side / 20));
  let best = -1, bx = 0.5, by = 0.5;
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      let sum = 0;
      for (let dy = -r; dy <= r; dy++) for (let dx = -r; dx <= r; dx++) sum += light[Math.min(h - 1, Math.max(0, y + dy)) * w + Math.min(w - 1, Math.max(0, x + dx))];
      if (sum > best) [best, bx, by] = [sum, (x + 0.5) / w, (y + 0.5) / h];
    }
  }
  return { center: `${bx.toFixed(2)} ${by.toFixed(2)}` };
}

/* --- on a layer --- */
const READY: [string, Key, Made][] = [
  // Over nothing until the author paints the hair: a guess of where it is would move the face with it.
  ['hair', 'ready.hair', { type: 'bend', values: { strength: 0.2, period: 4, waves: 0.35 }, area: 'none', paints: 'ready.hair.paint' }],
  // Below its horizon only where the author paints the water: floors and pillars there stay still.
  ['water', 'ready.water', { type: 'water', values: { horizon: '0.58 0.58' }, area: 'none', paints: 'ready.water.paint' }],
  ['breathing', 'ready.breathing', { type: 'breathe', values: { amount: 0.01, period: 4.5 }, area: 'middle' }],
  // From where the picture is brightest, when it can be told.
  ['rays', 'ready.rays', { type: 'rays', values: { strength: 0.15, length: 0.6, center: '0.3 0' }, rises: { name: 'strength', amplitude: 0.08, period: 7 }, look: brightest }],
  ['glow', 'ready.glow', { type: 'glow', values: { strength: 0.3, radius: 0.04, threshold: 0.75 }, rises: { name: 'strength', amplitude: 0.15, period: 5 } }],
  ['clouds', 'ready.clouds', { type: 'flow', values: { direction: 0, speed: 0.05, amount: 0.014 }, area: 'upper', edge: 50 }],
];
export const MOTIONS: Ready[] = READY.map(([name, label, made]) => on(name, label, made));

/* --- layers of their own --- */
// Where particles go: directly under the topmost picture cut out of the background, the figure, so that they never fall
// over a face; the item of the theme's stack they go over (sceneedit.cpp Apply's `over`, "" the background). On top of
// everything where there is no such picture.
export function behindFigure(s: ProjectScene): { over?: string } {
  const stack = getState().open?.stack ?? [], ground = groundOf(s)?.id;
  for (let i = stack.length - 1; i >= 0; i--) {
    const l = stack[i].kind === 'layer' ? findLayer(stack[i].id, s)?.layer : undefined;
    if (l?.kind === 'layer' && l.id !== ground) return { over: i > 0 ? stack[i - 1].id : '' };
  }
  return {};
}
function particles(name: string, values: Values, picture?: () => { width: number; height: number; bytes: string }): Ready {
  return {
    name, label: ('particles.' + name) as Key, icon: name, shows: { particles: { preset: name, values, sprite: !!picture } },
    make: s => {
      const id = nextId('particles', s);
      const edits: Edit[] = [{ do: 'add', kind: 'particles', preset: name, ...behindFigure(s) }];
      if (Object.keys(values).length) edits.push({ do: 'set', id, values });
      if (picture) edits.push({ do: 'wear', id, ...picture() });
      return { edits, layer: id };
    },
  };
}
// Long enough in the air to come all the way down; none like the next, and near and far: a few large near ones, blurred
// as before a lens focused beyond them, and many small sharp ones behind. `size` is the nearest ones'.
const DEPTH = { 'size-random': '0.6 1.4', 'opacity-random': '0.7 1', distance: '0 0.8', focus: 0.8, defocus: 0.6 };
export const FALLING: Ready[] = [
  particles('petals', { color: '#FFFFFF', size: 30, rate: 14, lifetime: 18, ...DEPTH }, drawPetal),
  particles('snow', { size: 10, rate: 48, lifetime: 24, max: 1600, ...DEPTH, 'size-random': '0.5 1.5', 'opacity-random': '0.6 1', distance: '0 0.9', focus: 0.9 }),
  // Streaks are not blurred: they are thin, and their speed blurs them already.
  particles('rain', { 'opacity-random': '0.4 1', distance: '0 0.7' }),
  particles('fireflies', { rate: 8, size: 14, ...DEPTH, distance: '0 0.6', focus: 0.6, defocus: 0.5 }),
];
// What the other kinds are added with besides their kind: points of light of every size and brightness.
export const OTHER_PARTICLES: Record<string, Values> = {
  stars: { 'size-random': '0.4 1.8', 'opacity-random': '0.3 1' },
  dust: { 'size-random': '0.4 1.8', 'opacity-random': '0.3 1', distance: '0 0.6' },
};

// The whole picture slowly nearer and farther and from side to side, never so far that its edge shows.
export const CAMERA_MOVES = (s: ProjectScene): Edit[] => [
  { do: 'motionAdd', motion: { kind: 'keys', property: 'scale', duration: 24, repeat: 'bounce', keys: [{ at: 0, value: 1.05, ease: 'smooth' }, { at: 24, value: 1.1, ease: 'smooth' }] } },
  { do: 'motionAdd', motion: { kind: 'wander', property: 'x', amplitude: Math.round(s.width * 0.015), period: 14 } },
  { do: 'motionAdd', motion: { kind: 'wander', property: 'y', amplitude: Math.round(s.height * 0.012), period: 18 } },
];

/* --- the author's own presets --- */
export type Adds = Pick<Ready, 'make' | 'look' | 'paints' | 'shows'>;
// One of them as a new effect or a new layer of particles. A preset has no area and no point of the picture: those are as
// the ready-made one of its name has them, the light looked for and the hair to be painted as with that.
export function ownEffect(p: OwnPreset): Adds {
  const type = p.type!, [name, , like] = READY.find(([n, , m]) => n === (p.as ?? type) && m.type === type) ?? [type, 'add.effect', { type, values: STARTS[type] ?? {} } as Made];
  const points = Object.fromEntries(Object.entries(like.values).filter(([k]) => effectInfo(type)?.params.find(a => a.name === k)?.type === 'pair'));
  const { make, look, paints, shows } = on(name, 'add.effect', { type, values: { ...points, ...p.values }, area: like.area, edge: like.edge, look: like.look, paints: like.paints });
  return {
    look, paints, shows,
    make: (s, layer, found) => {
      const made = make(s, layer, found);
      return { ...made, edits: [...made.edits, ...motionEdits(s, fitted(p, s), layer.id, `${made.effect}.`)] };
    },
  };
}
export function ownParticles(p: OwnPreset, worn: Worn[]): Adds {
  const preset = p.values.preset ?? Object.keys(theCatalog()?.presets ?? {})[0] ?? '';
  return {
    shows: { particles: { preset, values: {} } },
    make: s => {
      const id = nextId('particles', s);
      return { edits: [{ do: 'add', kind: 'particles', preset, ...behindFigure(s) }, ...dressed(s, id, p, worn)], layer: id };
    },
  };
}
