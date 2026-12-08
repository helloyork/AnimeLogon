// What "+" adds that is ready to use: effects and particles with values chosen by looking at them, over the part
// of the picture they are most often for. Each is made of the same effects the person can add and change one by
// one; which strengths an effect is offered in (the row over its values) is here as well.
import { nextId, type Edit, type Values } from './scene';
import type { Key } from '../i18n';
import { drawPetal } from './wornpictures';
import type { ProjectScene, SceneLayer } from '../types';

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
  // What it does to `layer`; with `select`, which of what it made is selected: a layer's or an effect's id.
  make(s: ProjectScene, layer: SceneLayer): { edits: Edit[]; layer?: string; effect?: string };
}

// One effect with its values, over an area (the four at a side from `edge` percent on), and what moves them: light
// does not move by itself. What it is made of is nobody else's to know: the list, the panel and the theme's file
// go by its name, which begins the effect's id.
interface Made { type: string; values: Values; area?: Area; edge?: number; rises?: { name: string; amplitude: number; period: number } }
const on = (name: string, label: Key, { type, values, area, edge, rises }: Made): Ready => ({
  name, label, icon: type,
  make: (s, layer) => {
    const id = nextId(name, s), edits: Edit[] = [{ do: 'effectAdd', id: layer.id, type, values, as: name }];
    if (area) edits.push({ do: 'maskAdd', id, area, ...(edge === undefined ? {} : { edge }), ...maskSize(layer, s) });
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

/* --- on a layer --- */
export const MOTIONS: Ready[] = [
  on('hair', 'ready.hair', { type: 'bend', values: { strength: 0.2, period: 4, waves: 0.35 }, area: 'middle' }),
  // Patches of it drift sideways, so that what stands in the water is hardly seen to bend.
  on('water', 'ready.water', { type: 'flow', values: { direction: 0, speed: 0.06, amount: 0.008 }, area: 'lower', edge: 58 }),
  on('breathing', 'ready.breathing', { type: 'breathe', values: { amount: 0.01, period: 4.5 }, area: 'middle' }),
  on('rays', 'ready.rays', { type: 'rays', values: { strength: 0.15, length: 0.6, center: '0.3 0' }, rises: { name: 'strength', amplitude: 0.08, period: 7 } }),
  on('glow', 'ready.glow', { type: 'glow', values: { strength: 0.3, radius: 0.04, threshold: 0.75 }, rises: { name: 'strength', amplitude: 0.15, period: 5 } }),
  on('clouds', 'ready.clouds', { type: 'flow', values: { direction: 0, speed: 0.05, amount: 0.014 }, area: 'upper', edge: 50 }),
];

/* --- layers of their own --- */
function particles(name: string, values: Values, picture?: () => { width: number; height: number; bytes: string }): Ready {
  return {
    name, label: ('particles.' + name) as Key, icon: name,
    make: s => {
      const id = nextId('particles', s);
      const edits: Edit[] = [{ do: 'add', kind: 'particles', preset: name }];
      if (Object.keys(values).length) edits.push({ do: 'set', id, values });
      if (picture) edits.push({ do: 'wear', id, ...picture() });
      return { edits, layer: id };
    },
  };
}
export const FALLING: Ready[] = [
  // Long enough in the air to come all the way down.
  particles('petals', { color: '#FFFFFF', size: 22, rate: 10, lifetime: 18 }, drawPetal),
  particles('snow', { rate: 32, lifetime: 24, max: 1600 }),
  particles('rain', {}),
  particles('fireflies', { rate: 8, size: 14 }),
];

// The whole picture slowly nearer and farther and from side to side, never so far that its edge shows.
export const CAMERA_MOVES = (s: ProjectScene): Edit[] => [
  { do: 'motionAdd', motion: { kind: 'keys', property: 'scale', duration: 24, repeat: 'bounce', keys: [{ at: 0, value: 1.05, ease: 'smooth' }, { at: 24, value: 1.1, ease: 'smooth' }] } },
  { do: 'motionAdd', motion: { kind: 'wander', property: 'x', amplitude: Math.round(s.width * 0.015), period: 14 } },
  { do: 'motionAdd', motion: { kind: 'wander', property: 'y', amplitude: Math.round(s.height * 0.012), period: 18 } },
];

/* --- the strengths an effect is offered in, and the amounts particles are --- */
export type Strengths = [Key, Values][];
const three = (names: [Key, Key, Key], ...values: [Values, Values, Values]): Strengths => names.map((n, i) => [n, values[i]]);
const strong: [Key, Key, Key] = ['scene.light', 'scene.medium', 'scene.strong'], many: [Key, Key, Key] = ['scene.few', 'scene.medium', 'scene.many'];
// By what an effect was added as, or else by its type.
const STRENGTHS: Record<string, Strengths> = {
  bend: three(['scene.breeze', 'scene.wind', 'scene.gale'], { strength: 0.1, period: 5 }, { strength: 0.2, period: 4 }, { strength: 0.45, period: 2.6 }),
  sway: three(['scene.breeze', 'scene.wind', 'scene.gale'], { strength: 6, period: 15 }, { strength: 12, period: 12 }, { strength: 22, period: 8.4 }),
  water: three(['scene.calm', 'scene.waves', 'scene.rough'], { speed: 0.04, amount: 0.004 }, { speed: 0.06, amount: 0.008 }, { speed: 0.12, amount: 0.016 }),
  wave: three(strong, { amplitude: 0.0015, period: 3.2 }, { amplitude: 0.003, period: 2.4 }, { amplitude: 0.008, period: 1.6 }),
  breathe: three(strong, { amount: 0.005 }, { amount: 0.01 }, { amount: 0.02 }),
  flow: three(strong, { speed: 0.03, amount: 0.007 }, { speed: 0.05, amount: 0.014 }, { speed: 0.1, amount: 0.028 }),
  rays: three(strong, { strength: 0.09 }, { strength: 0.15 }, { strength: 0.35 }),
  glow: three(strong, { strength: 0.18, radius: 0.03 }, { strength: 0.3, radius: 0.04 }, { strength: 0.7, radius: 0.06 }),
  haze: three(strong, { amount: 0.002 }, { amount: 0.005 }, { amount: 0.012 }),
};
export const strengthsOf = (as: string, type: string): Strengths | undefined => STRENGTHS[as] ?? STRENGTHS[type];
export const AMOUNTS: Record<string, Strengths> = {
  petals: three(many, { rate: 4 }, { rate: 10 }, { rate: 24 }),
  snow: three(many, { rate: 14 }, { rate: 32 }, { rate: 60 }),
  rain: three(many, { rate: 120 }, { rate: 300 }, { rate: 800 }),
  fireflies: three(many, { rate: 4 }, { rate: 8 }, { rate: 16 }),
  stars: three(many, { rate: 20 }, { rate: 60 }, { rate: 80 }),
  dust: three(many, { rate: 6 }, { rate: 15 }, { rate: 30 }),
};
// Which of them its values are at, or -1.
export const strengthAt = (s: Strengths, has: (name: string) => string) => s.findIndex(([, v]) => Object.entries(v).every(([k, x]) => Math.abs(+has(k) - Number(x)) < 1e-6));
