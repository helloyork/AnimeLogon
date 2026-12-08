// What "+" adds that is ready to use: effects and particles with values chosen by looking at them, over the part
// of the picture they are most often for. Each is made of the same effects the person can add and change one by
// one (the strengths they are offered in: strengths.ts).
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
  // Nothing is moved above its horizon, so it needs no area to begin with.
  on('water', 'ready.water', { type: 'water', values: { horizon: '0.58 0.58' } }),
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
