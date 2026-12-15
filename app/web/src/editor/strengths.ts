// The strengths an effect is offered in (its presets), and the amounts particles are.
import type { Key } from '../i18n';
import type { Values } from './scene';

export type Strengths = [Key, Values][];
const three = (names: [Key, Key, Key], ...values: [Values, Values, Values]): Strengths => names.map((n, i) => [n, values[i]]);
const strong: [Key, Key, Key] = ['scene.light', 'scene.medium', 'scene.strong'], many: [Key, Key, Key] = ['scene.few', 'scene.medium', 'scene.many'];
// By what an effect was added as and its type, or else by one of them.
const STRENGTHS: Record<string, Strengths> = {
  bend: three(['scene.breeze', 'scene.wind', 'scene.gale'], { strength: 0.1, period: 5 }, { strength: 0.2, period: 4 }, { strength: 0.45, period: 2.6 }),
  sway: three(['scene.breeze', 'scene.wind', 'scene.gale'], { strength: 6, period: 15 }, { strength: 12, period: 12 }, { strength: 22, period: 8.4 }),
  water: three(['scene.calm', 'scene.waves', 'scene.rough'], { strength: 0.1, speed: 0.7 }, { strength: 0.5, speed: 1 }, { strength: 0.9, speed: 1.5 }),
  // Water was made of the flow effect once, and projects have it.
  'water flow': three(['scene.calm', 'scene.waves', 'scene.rough'], { speed: 0.04, amount: 0.004 }, { speed: 0.06, amount: 0.008 }, { speed: 0.12, amount: 0.016 }),
  wave: three(strong, { amplitude: 0.0015, period: 3.2 }, { amplitude: 0.003, period: 2.4 }, { amplitude: 0.008, period: 1.6 }),
  breathe: three(strong, { amount: 0.005 }, { amount: 0.01 }, { amount: 0.02 }),
  flow: three(strong, { speed: 0.03, amount: 0.007 }, { speed: 0.05, amount: 0.014 }, { speed: 0.1, amount: 0.028 }),
  rays: three(strong, { strength: 0.09 }, { strength: 0.15 }, { strength: 0.35 }),
  glow: three(strong, { strength: 0.18, radius: 0.03 }, { strength: 0.3, radius: 0.04 }, { strength: 0.7, radius: 0.06 }),
  haze: three(strong, { amount: 0.002 }, { amount: 0.005 }, { amount: 0.012 }),
};
export const strengthsOf = (as: string, type: string): Strengths | undefined => STRENGTHS[`${as} ${type}`] ?? STRENGTHS[as] ?? STRENGTHS[type];
export const AMOUNTS: Record<string, Strengths> = {
  petals: three(many, { rate: 4 }, { rate: 10 }, { rate: 24 }),
  snow: three(many, { rate: 14 }, { rate: 32 }, { rate: 60 }),
  rain: three(many, { rate: 120 }, { rate: 300 }, { rate: 800 }),
  fireflies: three(many, { rate: 4 }, { rate: 8 }, { rate: 16 }),
  stars: three(many, { rate: 20 }, { rate: 60 }, { rate: 80 }),
  dust: three(many, { rate: 6 }, { rate: 15 }, { rate: 30 }),
};
// Those offered to choose from at the top of an effect's card (PresetPick.tsx): only where two or more values go
// together. Of one value, its slider is the choice; the strengths still say what it most often is (scenewords.ts).
export const presetsOf = (as: string, type: string): Strengths | undefined => {
  const s = strengthsOf(as, type);
  return s && Object.keys(s[0][1]).length > 1 ? s : undefined;
};
// Which of them its values are at, or -1.
export const strengthAt = (s: Strengths, has: (name: string) => string) => s.findIndex(([, v]) => Object.entries(v).every(([k, x]) => Math.abs(+has(k) - Number(x)) < 1e-6));
