// How layers, effects and their values are called and shown: the names, the units, what comes first. Which
// there are, and what each takes, is the native side's catalogue (scene.ts); a value that has no name here is
// shown by the one it has there.
import { known, t, type Key } from '../i18n';
import type { CatalogAttribute, ProjectScene, SceneEffect, SceneLayer, Setting } from '../types';
import type { View } from './fields';
import { addedAs, groundOf, isGround, scene, theCatalog } from './scene';
import { AMOUNTS, strengthsOf } from './strengths';

const named = (key: string, otherwise: string) => (known(key) ? t(key) : otherwise);

/* --- names --- */
export const effectName = (type: string) => named('effect.' + type, type);
export const particlesName = (preset: string) => named('particles.' + preset, preset);
// What the person called it, or what it is.
export function layerName(l: SceneLayer): string {
  if (l.named) return l.name;
  if (isGround(l.id)) return t('outline.background');
  const preset = l.kind === 'particles' ? l.attributes.preset : '';
  if (!preset) return l.name;
  const alike = scene()?.layers.filter(x => x.kind === 'particles' && !x.named && x.attributes.preset === preset) ?? [];
  const n = alike.findIndex(x => x.id === l.id);
  return particlesName(preset) + (n > 0 ? ` ${n + 1}` : '');
}
// What the person called it, or what it was added as, which its id begins with. Of several of one name on a
// layer, the later ones have a number.
const calledAs = (e: SceneEffect) => named('ready.' + addedAs(e), effectName(e.type));
export function effectLabel(l: SceneLayer, e: SceneEffect): string {
  if (e.name) return e.name;
  const alike = l.effects.filter(x => !x.name && calledAs(x) === calledAs(e)), n = alike.findIndex(x => x.id === e.id);
  return calledAs(e) + (n > 0 ? ` ${n + 1}` : '');
}
// What it is, for its tooltip: its name, what it was added as when the person named it otherwise, and its type as
// scene.xml writes it, for authors.
export function effectTitle(l: SceneLayer, e: SceneEffect): string {
  const name = effectLabel(l, e), was = calledAs(e);
  return name.startsWith(was) ? `${name} · ${e.type}` : `${name}\n${was} · ${e.type}`;
}
// `of` is an effect's type, a layer's kind, or `node` for what every layer has.
// What every effect takes (`mix`) is named once, under `effect`.
export const valueName = (of: string, name: string) => named(`param.${of}.${name}`, named(`param.effect.${name}`, name));
export const valueDetail = (of: string, name: string) => named(`param.${of}.${name}.detail`, named(`param.effect.${name}.detail`, '')) || undefined;
const FITS: Record<string, Key> = { cover: 'inspector.fit.fill', contain: 'inspector.fit.fit', stretch: 'inspector.fit.stretch' };
export function wordName(a: CatalogAttribute, word: string) {
  if (a.name === 'space') return t(word === 'screen' ? 'word.on_screen' : 'word.on_stage');
  return a.name === 'fit' && FITS[word] ? t(FITS[word]) : named('word.' + word, word);
}
// The blend modes are many: a line apart where image editors have one, before those that lighten, and so on.
const BLEND_GROUPS = ['darken', 'lighten', 'overlay', 'difference', 'hue'];
export const wordChoices = (a: CatalogAttribute) =>
  (a.words ?? []).map(w => ({ value: w, label: wordName(a, w), ...(a.name === 'blend' && BLEND_GROUPS.includes(w) && { apart: true }) }));

/* --- numbers: units, and how a slider runs --- */
type Unit = 'share' | 'part' | 'width' | 'height' | 'speed' | 'pull' | 'seconds' | 'degrees' | 'spin' | 'rate' | 'flow' | 'births' | 'pieces' | 'each' | 'pixels' | 'plain';
const UNITS: Record<string, Unit> = {
  strength: 'share', mix: 'share', threshold: 'share', opacity: 'share', 'opacity-end': 'share', depth: 'share', contrast: 'share', saturation: 'share',
  brightness: 'share', temperature: 'share', scale: 'share', 'scale-x': 'share', 'scale-y': 'share', fade: 'share', twinkle: 'share', waves: 'share',
  'water.size': 'share', 'water.speed': 'share', glints: 'share', 'breathe.amount': 'share', 'flicker.amount': 'share', 'tint.amount': 'share', 'grain.amount': 'share', 'rays.length': 'share',
  amount: 'part', amplitude: 'part', length: 'part', radius: 'part', 'sheen.width': 'part', 'haze.scale': 'part',
  period: 'seconds', lifetime: 'seconds', stretch: 'seconds',
  angle: 'degrees', rotation: 'degrees', spread: 'degrees', 'flow.direction': 'degrees', 'water.direction': 'degrees', spin: 'spin',
  'rings.speed': 'rate', 'jitter.rate': 'rate', 'flicker.rate': 'rate', 'particles.rate': 'births', max: 'pieces', drag: 'each', 'grain.size': 'pixels',
  'flow.speed': 'flow', 'haze.speed': 'flow', 'speed-x': 'flow', 'speed-y': 'flow',
  'bone.x': 'share', 'bone.y': 'share',
  'sway.strength': 'degrees', 'sway.lean': 'degrees', lag: 'share', phase: 'share', irregularity: 'share', 'shape.weight': 'share',
  'node.x': 'width', 'node.width': 'width', 'node.y': 'height', 'node.height': 'height',
  'particles.size': 'height', 'particles.size-end': 'height', 'particles.sway': 'height', 'particles.speed': 'speed', 'particles.wind': 'speed', 'particles.gravity': 'pull',
  'size-random': 'share', 'speed-random': 'share', 'opacity-random': 'share', 'spin-random': 'share', 'rotation-random': 'degrees', distance: 'share', focus: 'share', defocus: 'share',
  'particles.turbulence': 'height', 'particles.turbulence-scale': 'height', 'particles.vortex-radius': 'height', 'particles.turbulence-speed': 'rate', 'particles.vortex': 'spin',
};
const unitOf = (of: string, name: string): Unit => UNITS[`${of}.${name}`] ?? UNITS[name] ?? 'plain';

// The part of the range a slider runs over: what the format takes, or where that goes far past anything of use,
// what one works in. The number typed beside it may be anything the format takes.
const REACH: Record<string, [number, number]> = {
  'node.scale': [0, 4], 'node.scale-x': [0, 4], 'node.scale-y': [0, 4], 'node.rotation': [-180, 180],
  'particles.rate': [0, 800], 'particles.lifetime': [0.1, 30], 'particles.speed': [0, 2000], 'particles.gravity': [-500, 500], 'particles.wind': [-400, 400],
  'particles.size': [0, 160], 'particles.size-end': [0, 160], 'particles.spin': [-720, 720], 'particles.sway': [0, 200],
  'particles.stretch': [0, 0.2], 'particles.max': [1, 4000], 'particles.seed': [0, 100],
  'particles.size-random': [0, 3], 'particles.speed-random': [0, 3], 'particles.spin-random': [0, 3], 'particles.rotation-random': [-180, 360],
  'particles.turbulence': [0, 300], 'particles.turbulence-scale': [10, 1500], 'particles.turbulence-speed': [0, 3], 'particles.vortex': [-360, 360], 'particles.vortex-radius': [10, 3000],
  'bone.rotation': [-180, 180], 'bone.x': [-0.25, 0.25], 'bone.y': [-0.25, 0.25], 'bone.scale-x': [0, 2], 'bone.scale-y': [0, 2],
  'sway.strength': [0, 60], 'sway.lean': [-60, 60], 'sway.lag': [0, 1],
  period: [0.2, 20], angle: [-180, 180], 'flow.direction': [-180, 180], 'water.direction': [-180, 180], 'water.speed': [0, 4], 'water.size': [0.1, 4], 'flow.speed': [0, 2], 'haze.speed': [0, 3], 'rings.speed': [0, 3],
  'speed-x': [-1, 1], 'speed-y': [-1, 1], 'glow.radius': [0, 0.2], 'glow.strength': [0, 2], 'rays.strength': [0, 2], 'wave.amplitude': [0, 0.05], 'wave.length': [0.01, 1],
  'breathe.amount': [0, 0.08], 'flow.amount': [0, 0.1], 'haze.amount': [0, 0.03],
};
// Half the stage past each of its sides, for what is placed and sized on it.
function reachOf(of: string, a: CatalogAttribute): [number, number] {
  const unit = unitOf(of, a.name), side = unit === 'width' ? scene()?.width ?? 1920 : scene()?.height ?? 1080;
  const part = of === 'node' && (unit === 'width' || unit === 'height') ? (a.name === 'x' || a.name === 'y' ? [-side / 2, side * 1.5] : [0, side * 1.25]) : REACH[`${of}.${a.name}`] ?? REACH[a.name];
  const low = a.min ?? 0, high = a.max ?? 1;
  return part ? [Math.max(low, part[0]), Math.min(high, part[1])] : [low, high];
}
// What it most often is: of an effect offered in strengths the middle one's, of particles their kind's, else what
// it is unwritten. `as` is what the effect was added as, or the particles' kind.
function usual(of: string, a: CatalogAttribute, as: string): number {
  // What particles come to is most often what they were.
  const was = a.name.endsWith('-end') && theCatalog()?.layers.particles.find(x => x.name === a.name.slice(0, -4));
  if (was) return usual(of, was, as);
  const set = of === 'particles' ? AMOUNTS[as] : strengthsOf(as, of);
  return Number(set?.[1]?.[1][a.name] ?? (of === 'particles' ? theCatalog()?.presets[as]?.[a.name] : undefined) ?? a.default);
}
export interface Scale {
  low: number;
  high: number;
  min: number;
  max: number;
  factor: number;  // what is shown is the value times this
  digits: number;
  unit: string;
  bend: number;    // the value is as far along as the slider's place to this power
}
// How many of the picture's pixels one unit of the project's stage is: the stage was made the shape of the picture the
// project began with, its shorter side 1080 (app/src/sceneedit.cpp FromPicture). 1 where there is no picture.
export function pixelsPerUnit(s: ProjectScene | null = scene()): number {
  const first = s && (groundOf(s) ?? s.layers.find(l => l.kind === 'layer')), picture = first && s!.assets.find(a => a.id === first.attributes.source);
  return picture?.width && s?.width ? picture.width / s.width : 1;
}
// How a value is shown: in what unit, scaled how, with how many digits: enough for what it most often is.
// `whole` for a layer that fills the display, whose height is the display's. With `pixels`, how many of the picture's
// pixels a unit of the stage is, places, sizes and speeds on the stage are in those pixels, as in an image editor;
// without, in percent of the stage (a setting of an installed theme, which has no picture to count).
function shownAs(of: string, name: string, stage: { width: number; height: number }, span: number, is: number, whole: boolean, pixels?: number) {
  const unit = unitOf(of, name), inPixels = pixels !== undefined && ['width', 'height', 'speed', 'pull'].includes(unit);
  const factor = inPixels ? pixels : ['share', 'part', 'flow'].includes(unit) ? 100 : unit === 'width' ? 100 / stage.width : ['height', 'speed', 'pull'].includes(unit) ? 100 / stage.height : 1;
  const said: Record<Unit, string> = {
    share: '%', part: t(whole ? 'unit.picture_height' : 'unit.percent_height'), width: t('unit.picture_width'), height: t('unit.picture_height'), speed: t('unit.percent_second'), pull: t('unit.percent_second2'),
    seconds: t('unit.seconds'), degrees: '°', spin: t('unit.degrees_second'), rate: t('unit.per_second'), flow: t(whole ? 'unit.percent_second' : 'unit.layer_second'), births: t('unit.births'),
    pieces: t('unit.pieces'), each: t('unit.each_second'), pixels: t('unit.pixels'), plain: '',
  };
  if (inPixels) Object.assign(said, { width: 'px', height: 'px', speed: 'px/s', pull: 'px/s²' });
  const shown = Math.abs(is * factor), room = span * factor, round = ['degrees', 'spin', 'pieces', 'births'].includes(unit) || name === 'seed';
  // A bone is posed to tenths of a degree.
  const digits = of === 'bone' && unit === 'degrees' ? 1 : round || (inPixels && of === 'node') ? 0 : of === 'node' && (unit === 'width' || unit === 'height') ? 1
    : Math.max(room >= 100 ? 0 : room >= 10 ? 1 : 2, shown > 0 && shown < 1 ? 2 : shown > 0 && shown < 10 && unit !== 'share' ? 1 : 0);
  return { factor, digits, unit: said[unit] };
}
// The same for a setting of an installed theme, which has only what it is the value of.
export function settingView(s: Setting): View & { step: number } {
  const u = s.uses!, of = known(`param.${u.of}.${u.name}`) ? u.of : 'node', v = shownAs(of, u.name, u, s.max - s.min, +u.usual, u.full);
  return { factor: v.factor, digits: v.digits, unit: () => v.unit, step: +(1 / v.factor / 10 ** v.digits).toFixed(8) };
}

const PLACE = 0.4;
// How a number is shown and set. Where what it most often is would stand in the first or the last fifth of its
// slider, the slider runs unevenly, so that it stands at about its middle.
export function scaleOf(of: string, a: CatalogAttribute, as = '', whole = true, onScreen = false): Scale {
  // Placed by the screen, x and y are written in percent of the screen's height from the corner or edge the
  // anchor names (the scene format's space="screen"), whatever the screen's shape: shown as they are written.
  // Across, that is up to some two and a half screen heights on the widest screens.
  if (onScreen && of === 'node' && (a.name === 'x' || a.name === 'y')) {
    const reach = a.name === 'x' ? 250 : 100, low = Math.max(a.min ?? -reach, -reach), high = Math.min(a.max ?? reach, reach);
    return { low, high, min: a.min ?? low, max: a.max ?? high, factor: 1, digits: 1, unit: t('unit.screen_height'), bend: 1 };
  }
  const [low, high] = reachOf(of, a), is = usual(of, a, as), stage = scene() ?? { width: 1920, height: 1080 };
  const at = (is - low) / (high - low), uneven = of !== 'node' && at > 0.001 && at < 0.999 && (at < 0.2 || at > 0.8);
  return { low, high, min: a.min ?? low, max: a.max ?? high, ...shownAs(of, a.name, stage, high - low, is, whole, pixelsPerUnit()), bend: uneven ? Math.log(at) / Math.log(at < 0.2 ? PLACE : 1 - PLACE) : 1 };
}

/* --- order: what is used most first --- */
const ORDER: Record<string, string[]> = {
  glow: ['strength', 'radius', 'threshold', 'color'],
  rays: ['strength', 'length', 'color', 'center'],
  sheen: ['strength', 'period', 'width', 'angle', 'color'],
  rings: ['amplitude', 'length', 'speed', 'center'],
  flow: ['amount', 'speed', 'direction'],
  water: ['strength', 'size', 'speed', 'direction', 'glints', 'horizon'],
};
export function inOrder(type: string, params: CatalogAttribute[]) {
  const order = ORDER[type] ?? [], place = (a: CatalogAttribute) => order.indexOf(a.name) + 1 || 99;
  return [...params].sort((a, b) => place(a) - place(b));
}
// A layer of particles has many: the first group is open, the others fold.
export const PARTICLE_GROUPS: [string, Key, string[]][] = [
  ['common', 'scene.particles', ['rate', 'size', 'speed', 'wind', 'color']],
  // Each particle its own, and near and far: what keeps them from looking pasted on.
  ['depth', 'scene.depth', ['size-random', 'opacity-random', 'speed-random', 'rotation-random', 'spin-random', 'distance', 'focus', 'defocus']],
  ['motion', 'scene.motion', ['emit', 'angle', 'spread', 'gravity', 'drag', 'sway', 'spin', 'lifetime', 'fade', 'twinkle', 'stretch', 'size-end', 'opacity-end', 'color-end']],
  // What carries them about after they are born.
  ['flow', 'scene.flow', ['turbulence', 'turbulence-scale', 'turbulence-speed', 'vortex', 'vortex-center', 'vortex-radius']],
];
