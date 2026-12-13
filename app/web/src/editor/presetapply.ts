// What a preset of the author's own holds of a scene, and the edits that put it into one (app/src/presetstore.h has the
// file): pure, of the scene and the catalogue given.
//
// A preset holds the values of an effect, a layer of particles, a chain's sway or its physics, and what moves them: keys,
// clips, waves, what follows the sound or data; of the camera, its motions. What belongs to one picture or one theme is
// not in it:
// - areas, and points of the picture (where rays come from, a horizon): where it is used, they stay as they are;
// - the theme's settings: a value left to whoever uses the theme is kept as it is by default, and so is one that
//   follows a setting. Where a preset is used on a value left to them, it stays theirs and begins at the preset's;
// - additive tracks that are muted;
// - where in its swing a strand is (phase and seed), which keeps strands side by side apart.
// Keys on the main timeline keep their seconds. Where the main timeline is as long as it was they go on it; elsewhere into
// a clip of that length, so that they run at the pace they had.
import type { CatalogAttribute, PresetBody, PresetKind, ProjectScene, SceneCatalog, SceneClip, SceneEffect, SceneLayer, SceneMotion, SceneSetting, Worn } from '../types';
import type { Edit, Values } from './scene';
import { NATURE } from './physics';
import { keysAt, keysOfMotion, motionsOf, mutedTrack, numbers, spanOfInput, weightOf, written } from './sheet';
import { clipAdd, trackRemove, tracksOf } from './tracks';

// What a preset is taken of, or put on.
export type PresetOf =
  | { kind: 'effect'; layer: SceneLayer; effect: SceneEffect }
  | { kind: 'particles'; layer: SceneLayer }
  | { kind: 'sway' | 'physics'; layer: SceneLayer; bone: string }  // the chain's first bone
  | { kind: 'camera' };

/* --- what each kind has --- */
const CAMERA_MOVES = ['x', 'y', 'scale', 'rotation'];
const LIVES = ['size', 'opacity', 'color'];

type Place = Pick<CatalogAttribute, 'name' | 'default'>;
// The values a preset of a kind holds, with what each is when it is not written.
export function valuesIn(kind: PresetKind, type: string | undefined, catalog: SceneCatalog): Place[] {
  switch (kind) {
    // A point of the picture is of that picture.
    case 'effect': return (catalog.effects.find(e => e.type === type)?.params ?? []).filter(a => a.type !== 'pair' && a.type !== 'asset');
    case 'particles': return [...catalog.layers.particles.filter(a => a.name !== 'source' && a.type !== 'asset'), ...catalog.layers.node.filter(a => a.name === 'opacity' || a.name === 'blend')];
    case 'sway': return catalog.layers.sway.filter(a => a.name !== 'phase' && a.name !== 'seed');
    case 'physics': return NATURE.map(name => ({ name, default: '' }));
    case 'camera': return [];
  }
}
const movable = (of: PresetOf, catalog: SceneCatalog) =>
  of.kind === 'camera' ? CAMERA_MOVES : valuesIn(of.kind, of.kind === 'effect' ? of.effect.type : undefined, catalog).map(a => a.name);

// What has the motions: the layer, the bone, or the camera; and what its properties begin with there.
const holderOf = (of: PresetOf) => (of.kind === 'camera' ? '' : of.kind === 'sway' || of.kind === 'physics' ? `${of.layer.id}/${of.bone}` : of.layer.id);
const leadOf = (of: PresetOf) => (of.kind === 'effect' ? `${of.effect.id}.` : of.kind === 'sway' ? 'sway.' : '');
// Its values as they are written.
function writtenIn(of: PresetOf): Record<string, string> {
  switch (of.kind) {
    case 'effect': return of.effect.params;
    case 'particles': return of.layer.attributes;
    case 'sway': return Object.fromEntries(Object.entries(of.layer.bones?.find(b => b.id === of.bone)?.values ?? {}).filter(([k]) => k.startsWith('sway.')).map(([k, v]) => [k.slice(5), v]));
    default: return {};
  }
}
const wornBy = (layer: SceneLayer) => (layer.attributes.source ?? '').split(' ').filter(x => x && !x.startsWith('$'));

/* --- taking one --- */
// A value without the theme's settings: what one is by default.
function plain(value: string, s: ProjectScene): string | null {
  if (!value.startsWith('$')) return value;
  const set = s.settings.find(x => x.id === value.slice(1));
  if (!set || set.kind === 'image') return null;
  return set.kind === 'toggle' ? set.options?.[set.default === 'on' ? 0 : 1]?.value ?? null : set.default;
}
// Which attributes a motion of a kind has, in the order they are kept.
const PARTS: Record<SceneMotion['kind'], (keyof SceneMotion)[]> = {
  keys: ['clip', 'by', 'duration', 'repeat', 'delay', 'gap', 'smoothing', 'add', 'id', 'weight'],
  wave: ['amplitude', 'period', 'phase'],
  wander: ['amplitude', 'period'],
  drive: ['by', 'from', 'to', 'range', 'smoothing'],
};

export function take(s: ProjectScene, of: PresetOf, catalog: SceneCatalog): PresetBody {
  const body: PresetBody = { kind: of.kind, values: {}, clips: [], motions: [], life: [], pictures: [] };
  if (of.kind === 'physics') {
    const p = s.physics?.[holderOf(of)];
    for (const name of NATURE) if (p) body.values[name] = String(p[name]);
    return body;
  }
  if (of.kind === 'effect') {
    body.type = of.effect.type;
    const as = of.effect.id.replace(/-\d+$/, '');
    if (/^[a-z]{1,20}$/.test(as) && as !== body.type) body.as = as;
  }
  if (of.kind === 'camera') Object.assign(body, { width: String(s.width), height: String(s.height) });
  const is = writtenIn(of);
  for (const { name } of valuesIn(of.kind, body.type, catalog)) {
    const value = is[name] === undefined ? null : plain(is[name], s);
    if (value !== null) body.values[name] = value;
  }
  if (of.kind === 'particles') {
    // Born where an area was painted, they are born all over instead.
    if (body.values.emit === 'mask') body.values.emit = 'area';
    for (const property of LIVES) {
      const keys = of.layer.life?.[property];
      if (keys?.length) body.life.push({ property, keys: keys.map(k => ({ ...k, value: plain(k.value, s) ?? '1' })) });
    }
    for (const id of wornBy(of.layer)) {
      const asset = s.assets.find(a => a.id === id);
      if (asset) body.pictures.push({ width: asset.width, height: asset.height, pixels: asset.pixels });
    }
  }

  const lead = leadOf(of), names = new Set(movable(of, catalog)), all = motionsOf(s, holderOf(of));
  const mine = all.filter(m => m.property.startsWith(lead) && names.has(m.property.slice(lead.length)) && !(m.add === 'true' && mutedTrack(s, m.id)));
  const tracks = new Map(mine.filter(m => m.add === 'true' && m.id).map((m, i) => [m.id!, `t${i + 1}`]));
  const clips = new Map<string, string>(), weights = new Map<string, string>();
  const clipOf = (id: string): string => {
    const was = s.clips.find(c => c.id === id), known = clips.get(id);
    if (known || !was) return known ?? '';
    const made = `c${clips.size + 1}`, { id: _, name, ...rest } = was;
    clips.set(id, made);
    body.clips.push({ id: made, name, ...rest });
    return made;
  };
  // What the setting a motion follows is by default: the motion is at one place then, and stays there.
  const still = (by: string | undefined) => (by?.startsWith('$') ? numbers(by, s)[0] : null);
  const add = (m: SceneMotion, property: string, settle: (value: string) => void) => {
    const out: SceneMotion & { name?: string } = { kind: m.kind, property };
    for (const part of PARTS[m.kind]) {
      const value = m[part];
      if (typeof value === 'string') Object.assign(out, { [part]: plain(value, s) ?? '0' });
    }
    if (m.kind === 'drive') {
      const at = still(m.by);
      if (at !== null) {
        const [low, high] = m.range ? numbers(m.range) : spanOfInput(m.by!, s), part = Math.min(1, Math.max(0, (at - low) / (high - low || 1)));
        const from = numbers(m.from ?? '0', s), to = numbers(m.to ?? '0', s);
        return settle(written(from.map((v, c) => v + ((to[c] ?? 0) - v) * part), m.from ?? '0'));
      }
    }
    if (m.kind === 'keys') {
      const at = still(m.by ?? s.clips.find(c => c.id === m.clip)?.by), adds = m.add === 'true', name = adds ? s.tracks?.[m.id ?? '']?.name : undefined;
      if (adds) Object.assign(out, { id: tracks.get(m.id ?? '') });
      if (name) out.name = name;
      if (at !== null) {
        const value = written(keysAt(keysOfMotion(m, s), at), plain(m.keys?.[0]?.value ?? '0', s) ?? '0');
        if (!adds) return settle(value);
        // An amount that is always added: one key, on a run of its own.
        for (const part of ['clip', 'by', 'smoothing'] as const) delete out[part];
        Object.assign(out, { duration: '1', keys: [{ at: '0', value }] });
      } else {
        if (m.clip) out.clip = clipOf(m.clip);
        out.keys = (m.keys ?? []).map(k => ({ ...k, value: plain(k.value, s) ?? '0' }));
      }
    }
    body.motions.push(out);
  };
  for (const m of mine) {
    const property = m.property.slice(lead.length);
    add(m, property, value => { body.values[property] = value; });
  }
  // What moves the tracks' weights, after the tracks.
  for (const m of all) {
    const track = tracks.get(weightOf(m.property) ?? '');
    if (track) add(m, `${track}.weight`, value => weights.set(track, value));
  }
  for (const m of body.motions) if (m.id && weights.has(m.id)) m.weight = weights.get(m.id);
  if (body.motions.some(onMain)) body.length = String(s.length || 12);
  return body;
}
const onMain = (m: SceneMotion) => m.kind === 'keys' && !m.clip && !m.by && !m.duration;

/* --- as it is in another scene --- */
const round = (n: number) => String(+n.toFixed(5));
const scaled = (value: string | undefined, by: number) => (value === undefined ? undefined : numbers(value).map(n => round(n * by)).join(' '));
// How far apart two lengths of the main timeline are the same one.
const SAME_LENGTH = 0.001;

// The preset as it is in `s`: keys of a main timeline of another length in a clip, a camera's way across the stage as long
// for the size of this one.
export function fitted(p: PresetBody & { name?: string }, s: Pick<ProjectScene, 'length' | 'width' | 'height'>): PresetBody {
  const body: PresetBody = { kind: p.kind, type: p.type, as: p.as, values: p.values, clips: [...p.clips], motions: p.motions, life: p.life, pictures: p.pictures };
  if (p.length && Math.abs(+p.length - (s.length || 12)) > SAME_LENGTH) {
    // In the order the keys name them, as `take` numbers them.
    let n = 1;
    while (body.clips.some(c => c.id === `c${n}`)) n++;
    const clip = `c${n}`;
    body.clips.push({ id: clip, name: p.name ?? '', length: p.length });
    body.motions = body.motions.map(m => (onMain(m) ? { ...m, clip } : m));
  } else if (p.length) body.length = p.length;
  if (p.kind === 'camera') {
    const wide = s.width / (+(p.width ?? s.width) || s.width), high = s.height / (+(p.height ?? s.height) || s.height);
    Object.assign(body, { width: String(s.width), height: String(s.height) });
    body.motions = body.motions.map(m => {
      const by = m.property === 'x' ? wide : m.property === 'y' ? high : 1;
      if (by === 1) return m;
      const out = { ...m };
      for (const part of ['amplitude', 'from', 'to'] as const) if (m[part] !== undefined) out[part] = scaled(m[part], by);
      if (m.keys) out.keys = m.keys.map(k => {
        const [x1, y1, x2, y2] = (k.handles ?? '').split(/[\s,]+/).map(Number);
        return { ...k, value: scaled(k.value, by)!, ...(k.handles ? { handles: [x1, round(y1 * by), x2, round(y2 * by)].join(' ') } : {}) };
      });
      return out;
    });
  }
  return body;
}

// Numbers as they compare, whatever they are written as; anything else as it is.
const alike = (value: string) => {
  const parts = value.trim().split(/\s+/);
  return parts.every(x => x !== '' && Number.isFinite(+x)) ? parts.map(x => String(+(+x).toFixed(4))).join(' ') : value.trim().toUpperCase();
};
// Whether two presets say the same. `plain`: what a value is where it is not written. Clips and tracks are named by the
// order they are met in, whatever they are called.
export function same(a: PresetBody, b: PresetBody, plain: (name: string, values: Record<string, string>) => string): boolean {
  const said = (p: PresetBody) => {
    const clips = new Map<string, string>(), tracks = new Map(p.motions.filter(m => m.id).map((m, i) => [m.id!, `t${i}`]));
    const motions = p.motions.map(m => {
      const property = tracks.has(weightOf(m.property) ?? '') ? `${tracks.get(weightOf(m.property)!)}.weight` : m.property;
      const { name: _, keys, ...rest } = m, clip = p.clips.find(c => c.id === m.clip);
      if (clip && !clips.has(clip.id)) clips.set(clip.id, `c${clips.size}`);
      return [...Object.entries({ ...rest, property, ...(m.id ? { id: tracks.get(m.id)! } : {}), ...(clip ? { clip: clips.get(clip.id)! } : {}) }).filter(([, v]) => v !== undefined).map(([k, v]) => `${k}=${alike(String(v))}`).sort(),
        ...(keys ?? []).map(k => Object.entries(k).filter(([, v]) => v !== undefined).map(([n, v]) => `${n}=${alike(String(v))}`).sort().join())];
    });
    const runs = [...clips.keys()].map(id => Object.entries(p.clips.find(c => c.id === id)!).filter(([k, v]) => k !== 'id' && k !== 'name' && v !== undefined).map(([k, v]) => `${k}=${alike(String(v))}`).sort());
    const life = p.life.map(l => [l.property, ...l.keys.map(k => Object.entries(k).filter(([, v]) => v !== undefined).map(([n, v]) => `${n}=${alike(String(v))}`).sort().join())]).sort();
    return JSON.stringify([p.kind, p.type ?? '', motions, runs, life, p.pictures.map(i => i.pixels)]);
  };
  if (said(a) !== said(b)) return false;
  return [...new Set([...Object.keys(a.values), ...Object.keys(b.values)])].every(k => alike(a.values[k] ?? plain(k, a.values)) === alike(b.values[k] ?? plain(k, b.values)));
}

// Which of the presets whose values something has it is said to be as: the one of the author's own (`own`, by their ids) that
// was chosen for it, else ours, by its place in the list, else the first of the author's own.
export const saidAs = (own: string[], ours: number, chosen: string): string => (own.includes(chosen) ? chosen : ours >= 0 ? String(ours) : own[0] ?? '');

/* --- putting one --- */
// What takes away what moves `of`'s values, or only what `which` says, each by where it is once those before it are gone.
function unmoved(s: ProjectScene, of: PresetOf, catalog: SceneCatalog, which: (m: SceneMotion, name: string) => boolean = () => true): Edit[] {
  const id = holderOf(of), lead = leadOf(of), names = new Set(movable(of, catalog));
  const all = motionsOf(s, id), mine = (m: SceneMotion) => m.property.startsWith(lead) && names.has(m.property.slice(lead.length)) && which(m, m.property.slice(lead.length));
  const tracks = all.filter(m => mine(m) && m.add === 'true' && m.id), weighed = new Set(tracks.map(m => `${m.id}.weight`));
  // A track goes with what moves its weight.
  const left = all.filter(m => !tracks.includes(m) && !weighed.has(m.property));
  return [...tracks.map(m => trackRemove({ id, property: m.property, track: m.id })),
    ...left.map((m, at) => ({ m, at })).filter(x => mine(x.m)).reverse().map(x => ({ do: 'motionRemove', id, at: x.at }))];
}

// What takes away what sets these values of `of`, or adds keys to them, so that they are what they are set to: for the
// presets that are values alone. Waves go on round the new value.
export const unset = (s: ProjectScene, of: PresetOf, catalog: SceneCatalog, names: readonly string[]) =>
  unmoved(s, of, catalog, (m, name) => names.includes(name) && (m.kind === 'keys' || m.kind === 'drive'));

// The number the next id of `stem` has, after every one there is (sceneedit.cpp NewId).
function after(stem: string, ids: Iterable<string>): number {
  let most = 0;
  for (const id of ids) {
    const n = id.startsWith(stem + '-') ? /^\d+$/.exec(id.slice(stem.length + 1)) : null;
    if (n) most = Math.max(most, +n[0]);
  }
  return most + 1;
}

// What puts a preset's motions on `id`, where its properties begin with `lead`. A clip the scene has already, of that name
// and timing, is used again.
export function motionEdits(s: ProjectScene, p: PresetBody, id: string, lead: string): Edit[] {
  const edits: Edit[] = [], clips = new Map<string, string>(), used = new Set<string>();
  let nextClip = after('clip', s.clips.map(c => c.id)), nextTrack = after('track', [...tracksOf(s).map(t => t.motion.id ?? ''), ...Object.keys(s.tracks ?? {})]);
  const said = ({ id: _, ...c }: SceneClip) => JSON.stringify(Object.entries({ ...c, name: c.name ?? '' }).filter(([, v]) => v !== undefined).map(([k, v]) => [k, k === 'name' ? v : alike(String(v))]).sort());
  for (const c of p.clips) {
    const there = s.clips.find(x => !used.has(x.id) && said(x) === said(c));
    if (there) {
      used.add(there.id);
      clips.set(c.id, there.id);
      continue;
    }
    const made = `clip-${nextClip++}`, { id: _, name, ...values } = c;
    clips.set(c.id, made);
    edits.push(clipAdd(values as Values));
    if (name) edits.push({ do: 'rename', id: made, name });
  }
  const tracks = new Map(p.motions.filter(m => m.id).map(m => [m.id!, `track-${nextTrack++}`]));
  for (const m of p.motions) {
    const { name, ...rest } = m, track = weightOf(m.property);
    const motion = { ...rest, property: track && tracks.has(track) ? `${tracks.get(track)}.weight` : lead + m.property, ...(m.clip ? { clip: clips.get(m.clip) } : {}), ...(m.id ? { id: tracks.get(m.id) } : {}) };
    edits.push({ do: 'motionAdd', id, motion });
    if (name && m.id) edits.push({ do: 'rename', id: tracks.get(m.id), name });
  }
  return edits;
}

// What gives particles their curves and pictures, beside their values: what they have instead goes first, in `before`.
function particleEdits(layer: SceneLayer | null, id: string, p: PresetBody, worn: Worn[], s: ProjectScene): { before: Edit[]; after: Edit[] } {
  const has = layer ? wornBy(layer).map(x => s.assets.find(a => a.id === x)?.pixels) : [], wants = p.pictures.map(i => i.pixels);
  return {
    before: LIVES.filter(property => layer?.life?.[property]?.length).map(property => ({ do: 'lifeSet', id, property, keys: [] })),
    after: [
      ...p.life.map(l => ({ do: 'lifeSet', id, property: l.property, keys: l.keys })),
      ...(has.join() === wants.join() ? [] : worn.length ? worn.map((w, i) => ({ do: 'wear', id, ...w, ...(i ? { add: true } : {}) })) : has.length ? [{ do: 'set', id, values: { source: null } }] : []),
    ],
  };
}

// The edits that make `of` what the preset says: its values and what moves them, and nothing else. `worn`: the preset's
// pictures. `name`: what the tracks of a chain's physics are called.
export function put(s: ProjectScene, of: PresetOf, preset: PresetBody & { name?: string }, catalog: SceneCatalog, { worn = [], name = '' }: { worn?: Worn[]; name?: string } = {}): Edit[] {
  const id = holderOf(of), p = fitted(preset, s);
  if (of.kind === 'physics') return [{ do: 'physicsSet', id, values: Object.fromEntries(NATURE.map(n => [n, n in p.values ? +p.values[n] : null])), name }];
  const is = writtenIn(of), values: Values = {}, settings = new Map<string, string>();
  for (const a of valuesIn(of.kind, p.type, catalog)) {
    const now = is[a.name], want = p.values[a.name];
    // Where they are born is painted: that area is the picture's.
    if (of.kind === 'particles' && a.name === 'emit' && now === 'mask') continue;
    const set = now?.startsWith('$') ? s.settings.find(x => x.id === now.slice(1)) : undefined;
    if (set) {
      const value = begins(set, want ?? a.default);
      if (value !== null && value !== set.default) settings.set(set.id, value);
    } else if (now !== want) values[a.name] = want ?? null;
  }
  const named = of.kind === 'sway' ? Object.fromEntries(Object.entries(values).map(([k, v]) => ['sway.' + k, v])) : values;
  const set: Edit[] = !Object.keys(values).length ? [] : [of.kind === 'effect' ? { do: 'effectSet', effect: of.effect.id, values: named } : { do: of.kind === 'sway' ? 'boneSet' : 'set', id, values: named }];
  const { before, after } = of.kind === 'particles' ? particleEdits(of.layer, id, p, worn, s) : { before: [], after: [] };
  return [...unmoved(s, of, catalog), ...before, ...[...settings].map(([setting, value]) => ({ do: 'setting', id: setting, default: value })), ...set, ...after, ...motionEdits(s, p, id, leadOf(of))];
}
// What a setting is by default for its value to be `value`: within its range, of its own kind; null for one that cannot say it.
function begins(set: SceneSetting, value: string): string | null {
  if (set.kind === 'number') return Number.isFinite(+value) ? round(Math.min(set.max ?? Infinity, Math.max(set.min ?? -Infinity, +value))) : null;
  if (set.kind === 'color') return value.startsWith('#') ? value : null;
  if (set.kind === 'choice') return set.options?.some(o => o.value === value) ? value : null;
  if (set.kind === 'toggle') {
    const at = set.options?.findIndex(o => o.value === value) ?? -1;
    return at < 0 ? null : at ? 'off' : 'on';
  }
  return null;
}

// What a value is where it is not written, for `same`.
export const defaultOf = (p: Pick<PresetBody, 'kind' | 'type'>, catalog: SceneCatalog) => {
  const all = new Map(valuesIn(p.kind, p.type, catalog).map(a => [a.name, a.default]));
  return (name: string, values: Record<string, string>): string => {
    // Particles at the end of their life are what they were.
    const first = p.kind === 'particles' && !(name in (catalog.presets[values.preset ?? ''] ?? {})) && name.endsWith('-end') ? name.slice(0, -4) : '';
    if (first && first !== 'opacity') return values[first] ?? catalog.presets[values.preset ?? '']?.[first] ?? all.get(first) ?? '';
    return (p.kind === 'particles' ? catalog.presets[values.preset ?? '']?.[name] : undefined) ?? (first ? '1' : all.get(name) ?? '');
  };
};

// The edits that make a layer just added, whose id will be `id` and which has nothing yet, particles the preset says.
export function dressed(s: ProjectScene, id: string, preset: PresetBody & { name?: string }, worn: Worn[]): Edit[] {
  const p = fitted(preset, s), { preset: _, ...values } = p.values;
  return [...(Object.keys(values).length ? [{ do: 'set', id, values }] : []), ...particleEdits(null, id, p, worn, s).after, ...motionEdits(s, p, id, '')];
}
