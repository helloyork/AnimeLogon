// The presets an effect is offered in: values that are set together, each shown by a thumbnail of what it does
// (PresetRow.tsx, presetlook.ts). Only effects with two or more values that go together have them: of one value,
// its slider is the choice. What a value most often is, the slider's middle, comes from here too.
import type { Values } from './scene';

// What a preset's thumbnail draws, from the values it sets, in the thumbnail's terms: how far a thing moves as a
// share of its length, in what time, how fast a pattern runs, how strong and wide a light is. One effect's presets
// are drawn to one scale, so that they compare as they do on the stage.
export type Look =
  | { kind: 'swing'; reach: number; seconds: number }
  | { kind: 'wave'; reach: number; seconds: number }
  | { kind: 'water'; reach: number; speed: number }
  | { kind: 'drift'; reach: number; speed: number }
  | { kind: 'glow'; strength: number; radius: number };

export interface Offer {
  presets: Values[];
  look: (v: Values) => Look;
}
// A chain of bones sways over so many swings, after which it repeats (rig.ts); its presets are written for three.
export const SWINGS = 3;
const n = (v: Values, name: string) => Number(v[name] ?? 0);
// By what an effect was added as and its type, or else by one of them. The second of each is what it is added as.
const OFFERS: Record<string, Offer> = {
  // Over the area it bends the picture as far as `strength` of its height times an eighth at the far edge.
  bend: {
    presets: [{ strength: 0.1, period: 5 }, { strength: 0.2, period: 4 }, { strength: 0.45, period: 2.6 }, { strength: 0.35, period: 7 }],
    look: v => ({ kind: 'swing', reach: n(v, 'strength'), seconds: n(v, 'period') }),
  },
  sway: {
    presets: [{ strength: 6, period: 15 }, { strength: 12, period: 12 }, { strength: 22, period: 8.4 }, { strength: 18, period: 21 }],
    look: v => ({ kind: 'swing', reach: Math.sin((n(v, 'strength') * Math.PI) / 180), seconds: n(v, 'period') / SWINGS }),
  },
  water: {
    presets: [{ strength: 0.1, speed: 0.7 }, { strength: 0.5, speed: 1 }, { strength: 0.9, speed: 1.5 }],
    look: v => ({ kind: 'water', reach: n(v, 'strength'), speed: n(v, 'speed') }),
  },
  // Water was made of the flow effect once, and projects have it.
  'water flow': {
    presets: [{ speed: 0.04, amount: 0.004 }, { speed: 0.06, amount: 0.008 }, { speed: 0.12, amount: 0.016 }],
    look: v => ({ kind: 'water', reach: (n(v, 'amount') / 0.016) * 0.9, speed: n(v, 'speed') / 0.06 }),
  },
  wave: {
    presets: [{ amplitude: 0.0015, period: 3.2 }, { amplitude: 0.003, period: 2.4 }, { amplitude: 0.008, period: 1.6 }],
    look: v => ({ kind: 'wave', reach: n(v, 'amplitude') / 0.008, seconds: n(v, 'period') }),
  },
  flow: {
    presets: [{ speed: 0.03, amount: 0.007 }, { speed: 0.05, amount: 0.014 }, { speed: 0.1, amount: 0.028 }],
    look: v => ({ kind: 'drift', reach: n(v, 'amount') / 0.028, speed: n(v, 'speed') / 0.05 }),
  },
  glow: {
    presets: [{ strength: 0.18, radius: 0.03 }, { strength: 0.3, radius: 0.04 }, { strength: 0.7, radius: 0.06 }, { strength: 0.25, radius: 0.12 }],
    look: v => ({ kind: 'glow', strength: n(v, 'strength'), radius: n(v, 'radius') }),
  },
};
const by = <T>(table: Record<string, T>, as: string, type: string): T | undefined => table[`${as} ${type}`] ?? table[as] ?? table[type];
export const offerOf = (as: string, type: string): Offer | undefined => by(OFFERS, as, type);

// What the values of the others most often are: as they are added.
const USUAL: Record<string, Values> = { breathe: { amount: 0.01 }, rays: { strength: 0.15 }, haze: { amount: 0.005 } };
export const usualOf = (as: string, type: string): Values | undefined => offerOf(as, type)?.presets[1] ?? by(USUAL, as, type);
// How many particles of each kind come a second, as they are added.
export const RATES: Record<string, number> = { petals: 10, snow: 32, rain: 300, fireflies: 8, stars: 60, dust: 15 };

// Which of them the values are at, or -1.
export const presetAt = (presets: Values[], has: (name: string) => string) =>
  presets.findIndex(v => Object.entries(v).every(([k, x]) => Math.abs(+has(k) - Number(x)) < 1e-6));
