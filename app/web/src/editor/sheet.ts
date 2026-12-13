// The dope sheet's model, as plain data (DopeSheet.tsx draws it; named apart from it, as Windows does not tell the two names apart): where the keys of a track lie on the scene's time
// (the main timeline over and over, a clip's runs, a run of the track's own), what a track's value is at a moment,
// the rows the sheet lists, and keys selected. The time a track's keys are written in is its own ("local"): seconds
// into the main timeline, the clip or its own run; the sheet shows them on the scene's time, where a clip's run may
// come round many times, and with rests between its runs that are worked out as the renderer works them out
// (common/src/scenegraph.cpp Local), so that what the sheet shows is when the stage shows it.
import type { BoneChain, ProjectScene, SceneClip, SceneLayer, SceneMotion } from '../types';
import { boneKey, countOf, type BoneAt } from './bonetree';
import { KEY_APART, tracksOf, type Ease, type KeysOf, type Track, type TrackRef } from './tracks';

/* --- the renderer's pseudo-random numbers (scenegraph.cpp Hash and Unit), in 32-bit unsigned arithmetic --- */
export function hash(a: number, b: number): number {
  a >>>= 0;
  b >>>= 0;
  let h = (Math.imul(a, 0x9e3779b1) ^ ((b + 0x7f4a7c15 + ((a << 6) >>> 0) + (a >>> 2)) >>> 0)) >>> 0;
  h ^= h >>> 16;
  h = Math.imul(h, 0x85ebca6b) >>> 0;
  h ^= h >>> 13;
  h = Math.imul(h, 0xc2b2ae35) >>> 0;
  h ^= h >>> 16;
  return h >>> 0;
}
export const unit = (seed: number, k: number) => hash(seed, Math.imul(k, 2654435761 | 0) >>> 0) / 4294967296;
const fold = (seed: number, text: string) => {
  for (let i = 0; i < text.length; i++) seed = hash(seed, text.charCodeAt(i));
  return seed;
};
// A clip's rests come from its id and its `seed`, wherever it is written.
export const clipSeed = (id: string, seed = 0) => hash(fold(0xc11b5eed, id), Math.trunc(seed));
// What a layer's, a bone's or the camera's motions draw their numbers from: the layer's id, and the bone's.
export function saltOf(holder: string): number {
  if (!holder || holder === '#camera') return hash(0xca3e1a00, 0);
  const slash = holder.indexOf('/'), part = holder.slice(slash + 1);
  const layer = fold(0x51a7e000, slash > 0 ? holder.slice(0, slash) : holder);
  if (slash < 0) return layer;
  // A shape of its rig, "shape:<id>", or a bone.
  return part.startsWith('shape:') ? fold(hash(layer, 0x5a9e), part.slice(6)) : fold(hash(layer, 0xb0e5), part);
}
// A motion's own numbers: its holder's, the property it moves and how many motions of that property come before it.
export function motionSeed(holder: string, motions: SceneMotion[], index: number): number {
  const m = motions[index];
  let nth = 1;
  for (let j = 0; j < index; j++) nth += +(motions[j].property === m.property);
  return hash(fold(saltOf(holder), m.property), nth);
}

/* --- what a track's keys run along --- */
export type Repeat = 'once' | 'loop' | 'bounce';
// Seconds: `length` of a run, repeated as `repeat` says after `delay`, resting `gapMin` to `gapMax` between runs.
// `main` for the main timeline's, `clip` the clip's id; `open` for that clip's own time, where the clip is open on the
// timeline (lieOf), which may run along an input from `low`.
export interface Run { length: number; repeat: Repeat; delay: number; gapMin: number; gapMax: number; seed: number; main?: boolean; clip?: string; open?: boolean; low?: number }
export type Along = Run | { input: string };
export const isInput = (a: Along): a is { input: string } => 'input' in a;

function gapOf(text: string | undefined): [number, number] {
  if (!text) return [0, 0];
  const dash = text.indexOf('-', 1), low = +(dash < 0 ? text : text.slice(0, dash));
  const high = dash < 0 ? low : +text.slice(dash + 1);
  return [Number.isFinite(low) ? low : 0, Number.isFinite(high) ? high : 0];
}
const repeatOf = (r: string | undefined): Repeat => (r === 'once' || r === 'bounce' ? r : 'loop');
export function alongOf(t: Track, s: Pick<ProjectScene, 'length' | 'clips' | 'layers' | 'camera'>): Along {
  const m = t.motion;
  if (m.by) return { input: m.by };
  if (m.clip) return clipRun(s.clips.find(x => x.id === m.clip) ?? { id: m.clip, name: '' });
  if (m.duration && +m.duration > 0) {
    const [gapMin, gapMax] = gapOf(m.gap);
    return { length: +m.duration, repeat: repeatOf(m.repeat), delay: +(m.delay ?? 0) || 0, gapMin, gapMax, seed: motionSeed(t.ref.id, motionsOf(s, t.ref.id), t.at) };
  }
  return mainRun(s.length);
}
// What a clip's keys run along: its runs on the scene's time, or its input.
export function clipRun(c: SceneClip): Along {
  if (c.by) return { input: c.by };
  const [gapMin, gapMax] = gapOf(c.gap);
  return { length: +(c.length ?? 1) || 1, repeat: repeatOf(c.repeat), delay: +(c.delay ?? 0) || 0, gapMin, gapMax, seed: clipSeed(c.id, +(c.seed ?? 0) || 0), clip: c.id };
}
export const mainRun = (length: number): Run => ({ length: length || 12, repeat: 'loop', delay: 0, gapMin: 0, gapMax: 0, seed: 0, main: true });
// The motions of a layer, a bone ("<layer>/<bone>") or the camera.
export function motionsOf(s: Pick<ProjectScene, 'layers' | 'camera'>, holder: string): SceneMotion[] {
  if (!holder || holder === '#camera') return s.camera.motions;
  const slash = holder.indexOf('/'), id = slash > 0 ? holder.slice(0, slash) : holder;
  const layer = findIn(s.layers, id);
  if (!layer) return [];
  return slash > 0 ? layer.bones?.find(b => b.id === holder.slice(slash + 1))?.motions ?? [] : layer.motions;
}
function findIn(layers: SceneLayer[], id: string): SceneLayer | undefined {
  for (const l of layers) {
    if (l.id === id) return l;
    const inner = l.layers && findIn(l.layers, id);
    if (inner) return inner;
  }
  return undefined;
}

/* --- a clip open on the timeline --- */
// Its own time, which the timeline shows in place of the scene's: from `low` to `high`, seconds into its run or what its
// `input` is ('' for none), and the steps the playhead and dragged keys go by.
export interface Open { clip: string; low: number; high: number; input: string; step: number }
// The lowest and the highest of an input (sceneedit.cpp InputSpan): a setting's range, a month, else 0 to 1.
export function spanOfInput(by: string, s: Pick<ProjectScene, 'settings'>): [number, number] {
  if (by === 'date.month') return [1, 12];
  const set = by.startsWith('$') ? s.settings?.find(x => x.id === by.slice(1)) : undefined;
  return set && set.min !== undefined && set.max !== undefined && set.min < set.max ? [set.min, set.max] : [0, 1];
}
// The time of day goes by five minutes, other inputs by a hundredth of their range, seconds by the frame, `rate` of them a second.
export function openOf(s: Pick<ProjectScene, 'clips' | 'settings'>, clip: string, rate = 30): Open | null {
  const c = s.clips.find(x => x.id === clip);
  if (!c) return null;
  if (!c.by) return { clip, low: 0, high: +(c.length ?? 1) || 1, input: '', step: 1 / rate };
  const [low, high] = spanOfInput(c.by, s);
  return { clip, low, high, input: c.by, step: c.by === 'clock.day' ? 1 / 288 : (high - low) / 100 };
}
// What the timeline draws a track's keys along: those of the open clip once, on its own time; else as alongOf says.
export const lieOf = (t: Track, s: Parameters<typeof alongOf>[1], open: Open | null): Along =>
  open && t.motion.clip === open.clip ? { length: open.high, low: open.low, repeat: 'once', delay: 0, gapMin: 0, gapMax: 0, seed: 0, clip: open.clip, open: true } : alongOf(t, s);

// Where a run is at the scene's moment t (scenegraph.cpp Local): held at its start before its delay; without rests
// repeated as asked; with rests, each run played once (bounce: there and back) and then resting at its start.
export function localAt(r: Run, t: number): number {
  t -= r.delay;
  const length = r.length;
  if (t <= 0 || length <= 0) return 0;
  const run = r.repeat === 'bounce' ? 2 * length : length;
  const back = (u: number) => (r.repeat === 'bounce' && u > length ? 2 * length - u : u);
  if (r.gapMax <= 0) {
    if (r.repeat === 'once') return Math.min(t, length);
    return back(t % run);
  }
  const mid = (r.gapMin + r.gapMax) / 2, half = (r.gapMax - r.gapMin) / 2, slot = run + mid;
  const k = Math.floor(t / slot), start = k * slot + half * unit(r.seed, k);
  return t >= start && t < start + run ? back(t - start) : 0;
}

// A run as it is shown on the scene's time: from `start` to `end`, its keys at start + at, or going back (a bounce's
// second half) at end - at. `n` counts them from the first.
export interface Pass { start: number; end: number; back: boolean; n: number }
// The passes of a run that show between `from` and `to`, at most `most`.
export function passesIn(r: Run, from: number, to: number, most = 400): Pass[] {
  const out: Pass[] = [], L = r.length;
  if (L <= 0) return out;
  const bounce = r.repeat === 'bounce', run = bounce ? 2 * L : L;
  const put = (start: number, n: number) => {
    if (start + L >= from && start <= to) out.push({ start, end: start + L, back: false, n });
    if (bounce && start + run >= from && start + L <= to) out.push({ start: start + L, end: start + run, back: true, n });
  };
  if (r.gapMax <= 0 && r.repeat === 'once') {
    put(r.delay, 0);
    return out;
  }
  const mid = (r.gapMin + r.gapMax) / 2, half = (r.gapMax - r.gapMin) / 2, slot = r.gapMax > 0 ? run + mid : run;
  const startOf = (k: number) => r.delay + k * slot + (r.gapMax > 0 ? half * unit(r.seed, k) : 0);
  // From the first that may reach `from`: a run starts at most half of the rests late.
  let k = Math.max(0, Math.floor((from - r.delay - run - half) / slot));
  for (; startOf(k) <= to && out.length < most; k++) put(startOf(k), k);
  return out;
}
// Where a key at `at` of a pass is on the scene's time.
export const timeOf = (p: Pass, at: number) => (p.back ? p.end - at : p.start + at);

/* --- a track's value at a moment --- */
// `bezier` and `handles` are an ease="bezier"'s control points in the two forms the format has (curves.ts says how they
// differ); a key with handles has no `bezier`.
export interface Key { at: number; v: number[]; ease: string; bezier: number[]; handles?: number[] }
const HEX = /^#([0-9a-f]{6})([0-9a-f]{2})?$/i;
// A value as numbers: a colour's components from 0 to 1, a number alone; a setting's default where one is written.
export function numbers(value: string, s?: Pick<ProjectScene, 'settings'>): number[] {
  if (value.startsWith('$')) {
    const set = s?.settings?.find(x => x.id === value.slice(1));
    if (set) return numbers(set.default, s);
  }
  const hex = HEX.exec(value.trim());
  if (hex) {
    const n = parseInt(hex[1], 16), a = hex[2] ? parseInt(hex[2], 16) : 255;
    return [(n >> 16) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255, a / 255];
  }
  const parts = value.trim().split(/\s+/).map(Number).filter(Number.isFinite);
  return parts.length ? parts : [0];
}
// Numbers as a value of the kind `like` is: a colour like a colour, else as numbers rounded to 5 places.
export function written(v: number[], like: string): string {
  if (HEX.test(like.trim()) || (like.startsWith('$') && v.length === 4)) {
    const c = (x: number) => Math.round(Math.min(1, Math.max(0, x)) * 255).toString(16).padStart(2, '0');
    return `#${c(v[0])}${c(v[1])}${c(v[2])}`.toUpperCase() + (v.length > 3 && Math.round(v[3] * 255) < 255 ? c(v[3]).toUpperCase() : '');
  }
  return v.map(x => String(+x.toFixed(5))).join(' ');
}
// A key as written, its control points as numbers.
export function keyOf(k: { at: string; value: string; ease?: string; bezier?: string; handles?: string }, s?: Pick<ProjectScene, 'settings'>): Key {
  const four = (text: string) => text.split(/[\s,]+/).filter(Boolean).map(Number);
  return { at: +k.at, v: numbers(k.value, s), ease: k.ease || 'linear', bezier: four(k.bezier ?? ''), ...(k.handles ? { handles: four(k.handles) } : {}) };
}
export const keysOfMotion = (m: SceneMotion, s?: Pick<ProjectScene, 'settings'>): Key[] => (m.keys ?? []).map(k => keyOf(k, s));
// Where along a cubic whose x goes from 0 to 1 by way of x1 and x2 its x is u (scenegraph.cpp ParameterAt).
export function parameterAt(x1: number, x2: number, u: number): number {
  const bx = (s: number) => 3 * (1 - s) * (1 - s) * s * x1 + 3 * (1 - s) * s * s * x2 + s * s * s;
  let lo = 0, hi = 1, s = u;
  for (let i = 0; i < 40; i++) { s = (lo + hi) / 2; if (bx(s) < u) lo = s; else hi = s; }
  return s;
}
function ease01(k: Key, u: number): number {
  switch (k.ease) {
    case 'smooth': return u * u * (3 - 2 * u);
    case 'in': return u * u;
    case 'out': return 1 - (1 - u) * (1 - u);
    case 'step': return u < 1 ? 0 : 1;
    case 'bezier': {
      const [x1 = 0.25, y1 = 0.1, x2 = 0.25, y2 = 1] = k.bezier, s = parameterAt(x1, x2, u);
      return 3 * (1 - s) * (1 - s) * s * y1 + 3 * (1 - s) * s * s * y2 + s * s * s;
    }
    default: return u;
  }
}
// An automatic ease's slope at key i: flat at the ends and where the values turn, never past a key (Fritsch, Carlson).
export function slope(keys: Key[], i: number, c: number): number {
  if (i === 0 || i + 1 >= keys.length) return 0;
  const p = keys[i - 1], k = keys[i], n = keys[i + 1];
  const before = (k.v[c] - p.v[c]) / (k.at - p.at), after = (n.v[c] - k.v[c]) / (n.at - k.at);
  if (before * after <= 0) return 0;
  const s = (n.v[c] - p.v[c]) / (n.at - p.at), most = 3 * Math.min(Math.abs(before), Math.abs(after));
  return Math.min(most, Math.max(-most, s));
}
// The keys' value at local time t (scenegraph.cpp KeysAt): held before the first and after the last; between two,
// eased as the earlier one says.
export function keysAt(keys: Key[], t: number): number[] {
  if (!keys.length) return [0];
  let a = 0;
  for (let i = 0; i < keys.length; i++) if (keys[i].at <= t) a = i;
  let b = a;
  for (let i = 0; i < keys.length; i++) if (keys[i].at > t) { b = i; break; }
  const ka = keys[a], kb = keys[b], width = Math.max(ka.v.length, kb.v.length);
  const va = (c: number) => ka.v[c] ?? 0, vb = (c: number) => kb.v[c] ?? 0;
  if (ka.ease === 'auto' && b !== a && kb.at > ka.at) {
    const dt = kb.at - ka.at, u = Math.min(1, Math.max(0, (t - ka.at) / dt)), u2 = u * u, u3 = u2 * u;
    const h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = 3 * u2 - 2 * u3, h11 = u3 - u2;
    return Array.from({ length: width }, (_, c) => h00 * va(c) + h10 * dt * slope(keys, a, c) + h01 * vb(c) + h11 * dt * slope(keys, b, c));
  }
  if (ka.handles && b !== a && kb.at > ka.at) {
    const [x1, up, x2, down] = ka.handles, s = parameterAt(x1, x2, Math.min(1, Math.max(0, (t - ka.at) / (kb.at - ka.at)))), r = 1 - s;
    return Array.from({ length: width }, (_, c) => r * r * r * va(c) + 3 * r * r * s * (va(c) + up) + 3 * r * s * s * (vb(c) + down) + s * s * s * vb(c));
  }
  const u = b === a || kb.at <= ka.at ? 0 : ease01(ka, Math.min(1, Math.max(0, (t - ka.at) / (kb.at - ka.at))));
  return Array.from({ length: width }, (_, c) => va(c) + (vb(c) - va(c)) * u);
}
// A track's value at a point of its own time, written as its keys are.
export const valueAlong = (t: Track, s: ProjectScene, at: number): string => written(keysAt(keysOfMotion(t.motion, s), at), t.motion.keys?.[0]?.value ?? '0');
// And at the scene's moment t; along an input, at its first key.
export function valueAt(t: Track, s: ProjectScene, time: number): string {
  const along = alongOf(t, s);
  return valueAlong(t, s, isInput(along) ? +(t.motion.keys?.[0]?.at ?? 0) : localAt(along, time));
}
// Where the scene's moment t is in a track's own time; null along an input.
export const localOf = (t: Track, s: ProjectScene, time: number): number | null => {
  const along = alongOf(t, s);
  return isInput(along) ? null : localAt(along, time);
};

/* --- what a value comes to --- */
// Additive tracks that are not heard: those the project has muted, and on a value one of whose tracks is played alone
// (`solo`, by their ids), everything but what is written for it and that track (app/src/sceneedit.h Drawn).
export interface Heard { solo?: ReadonlySet<string>; inputs?: (by: string) => number | null; plain?: boolean }
export const mutedTrack = (s: Pick<ProjectScene, 'tracks'>, id: string | undefined) => !!id && !!s.tracks?.[id]?.muted;
function noise(x: number, seed: number): number {
  const i = Math.floor(x), f = x - i, a = unit(seed, i), b = unit(seed, i + 1);
  return (a + (b - a) * f * f * (3 - 2 * f)) * 2 - 1;
}
// The keys of a motion as numbers, read once for each motion there is where no setting is among them.
const read = new WeakMap<SceneMotion, Key[]>();
function readKeys(m: SceneMotion, s: ProjectScene): Key[] {
  const was = read.get(m);
  if (was) return was;
  const keys = keysOfMotion(m, s);
  if (!m.keys?.some(k => k.value.startsWith('$'))) read.set(m, keys);
  return keys;
}
// What `property` of `holder` comes to at the scene's moment `time` with everything that moves it, as the renderer works
// it out (scenegraph.cpp Move): what is written for it, which its keys or its drive replace, then each additive track at
// its weight, then the waves and wanders. Null where that is not known: something follows the sound, or data nobody has
// said (`inputs`). With `plain`, without the waves and wanders. The sway of a chain, which turns its bones on top of
// this, is not in it.
export function resultAt(s: ProjectScene, holder: string, property: string, time: number, writtenAs: string, how: Heard = {}): number[] | null {
  const motions = motionsOf(s, holder), mine = motions.map((motion, at) => ({ motion, at })).filter(m => m.motion.property === property);
  const alone = mine.filter(m => m.motion.id && how.solo?.has(m.motion.id));
  let value = numbers(writtenAs, s);
  const input = (by: string | undefined) => (by ? how.inputs?.(by) ?? null : null);
  const keyed = (motion: SceneMotion, at: number): number[] | null => {
    const along = alongOf({ ref: { id: holder, property }, motion, at }, s), keys = readKeys(motion, s);
    if (!isInput(along)) return keysAt(keys, localAt(along, time));
    const now = input(along.input);
    return now === null ? null : keysAt(keys, now);
  };
  if (!alone.length) for (const { motion, at } of mine) {
    if (motion.kind === 'keys' && motion.add !== 'true') {
      const v = keyed(motion, at);
      if (!v) return null;
      value = v;
    } else if (motion.kind === 'drive') {
      const now = input(motion.by), [low, high] = motion.range ? numbers(motion.range) : spanOfInput(motion.by ?? '', s);
      if (now === null) return null;
      const part = Math.min(1, Math.max(0, (now - low) / (high - low || 1))), from = numbers(motion.from ?? '0', s), to = numbers(motion.to ?? '0', s);
      value = from.map((v, c) => v + ((to[c] ?? 0) - v) * part);
    }
  }
  for (const { motion, at } of mine) {
    if (motion.kind !== 'keys' || motion.add !== 'true' || (alone.length ? !how.solo!.has(motion.id!) : mutedTrack(s, motion.id))) continue;
    const v = keyed(motion, at), w = weightAt(s, holder, motion, time, how);
    if (!v || w === null) return null;
    value = value.map((x, c) => x + w * (v[c] ?? 0));
  }
  if (!alone.length && !how.plain) for (const { motion, at } of mine) {
    if (motion.kind !== 'wave' && motion.kind !== 'wander') continue;
    const amplitude = numbers(motion.amplitude ?? '0', s)[0], x = time / Math.max(0.05, numbers(motion.period ?? '1', s)[0]), seed = motionSeed(holder, motions, at);
    value[0] += amplitude * (motion.kind === 'wave' ? Math.sin(2 * Math.PI * (x + (motion.phase ? numbers(motion.phase, s)[0] : 0)))
      : 0.7 * noise(x, seed) + 0.3 * noise(x * 2.3 + 17, (seed ^ 0x5bd1e995) >>> 0));
  }
  return value;
}
// The weight an additive track is added at then, from 0 to 1; null where that is not known.
export function weightAt(s: ProjectScene, holder: string, motion: SceneMotion, time: number, how: Heard = {}): number | null {
  const w = resultAt(s, holder, `${motion.id}.weight`, time, motion.weight ?? '1', { inputs: how.inputs });
  return w && Math.min(1, Math.max(0, w[0]));
}
// The additive tracks of a value, in the order they are written.
export const addedTo = (s: ProjectScene, holder: string, property: string): SceneMotion[] =>
  motionsOf(s, holder).filter(m => m.kind === 'keys' && m.add === 'true' && m.property === property && m.id);
// The property an additive track of `holder` adds to; null where there is none called `track`.
export const addsTo = (s: ProjectScene, holder: string, track: string): string | null =>
  motionsOf(s, holder).find(m => m.kind === 'keys' && m.add === 'true' && m.id === track)?.property ?? null;
// Whether a track is not heard: an additive one that is muted or one beside another played alone, and what moves the
// weight of such a one; of that value too what sets it and its waves.
export function silent(ref: TrackRef, s: ProjectScene, solo: ReadonlySet<string>): boolean {
  const of = ref.track ?? weightOf(ref.property) ?? undefined;
  if (!solo.size && !of) return false;
  const property = ref.track || !of ? ref.property : addsTo(s, ref.id, of), alone = property ? addedTo(s, ref.id, property).filter(m => solo.has(m.id!)) : [];
  return alone.length ? !alone.some(m => m.id === of) : !!property && mutedTrack(s, of);
}
// Of `<track>.weight`, the track.
export const weightOf = (property: string): string | null => (property.endsWith('.weight') ? property.slice(0, -7) : null);

/* --- what moves without keys --- */
// A motion that has no keys in time: a wave, a wander, a value that follows the sound or data, in a straight line or along a
// curve (keys by an input), a chain's sway (`motion` then has the sway's period). It is read here and changed where the
// value's binding is.
export interface Auto { kind: 'wave' | 'wander' | 'drive' | 'keys' | 'sway'; motion: SceneMotion }
// What moves one value, on a row of its own: its track of keys, if it has one, and what is worked out. An additive track
// is apart from the one that sets the value, which the others are with. The sway of a bone is the property `sway`. `under`:
// 1 for an additive track, whose value has a lane before it whatever sets that, 2 for what moves such a track's weight.
// An additive track along an input is what is worked out in its lane.
export interface Lane { ref: TrackRef; track: Track | null; autos: Auto[]; under: number }
export const SWAY = 'sway';
export function lanesOf(s: ProjectScene): Lane[] {
  const out: Lane[] = [];
  const take = (id: string, motions: SceneMotion[], sway?: SceneMotion) => {
    const mine = new Map<string, Lane>();
    const lane = (ref: TrackRef) => {
      const key = `${ref.property}|${ref.track ?? ''}`, l = mine.get(key) ?? { ref, track: null, autos: [], under: ref.track ? 1 : 0 };
      if (!mine.has(key)) {
        mine.set(key, l);
        out.push(l);
      }
      return l;
    };
    if (sway) lane({ id, property: SWAY }).autos.push({ kind: 'sway', motion: sway });
    motions.forEach((motion, at) => {
      const added = motion.add === 'true' && !!motion.id;
      if (motion.kind === 'keys' && !motion.by) {
        const l = lane({ id, property: motion.property, ...(added ? { track: motion.id } : {}) });
        l.track = { ref: l.ref, motion, at };
      } else if (added || !motion.by?.startsWith('$')) {
        // One that follows a setting moves only as whoever uses the theme changes it.
        lane({ id, property: motion.property, ...(added ? { track: motion.id } : {}) }).autos.push({ kind: motion.kind, motion });
      }
    });
    if (!motions.some(m => m.add === 'true')) return;
    // Each value's additive tracks after it, and each one's weight after that.
    const all = [...mine.values()], from = out.length - all.length, weights = new Map<string, Lane>(), placed: Lane[] = [];
    for (const l of all) {
      const of = weightOf(l.ref.property);
      if (of && motions.some(m => m.id === of && m.add === 'true')) weights.set(of, { ...l, under: 2 });
    }
    const seen = new Set<string>();
    for (const l of all) {
      const property = l.ref.property;
      if (weights.has(weightOf(property) ?? '') || seen.has(property)) continue;
      seen.add(property);
      placed.push(mine.get(property + '|') ?? { ref: { id, property }, track: null, autos: [], under: 0 });
      for (const m of motions) {
        const adds = m.kind === 'keys' && m.add === 'true' && m.id && m.property === property ? mine.get(`${property}|${m.id}`) : undefined;
        if (!adds) continue;
        placed.push(adds);
        const weight = weights.get(m.id!);
        if (weight) placed.push(weight);
      }
    }
    out.splice(from, all.length, ...placed);
  };
  const walk = (layers: SceneLayer[]) => {
    for (const l of layers) {
      take(l.id, l.motions);
      for (const b of l.bones ?? []) take(`${l.id}/${b.id}`, b.motions, b.sways ? { kind: 'wave', property: SWAY, period: b.values['sway.period'] ?? '6' } : undefined);
      if (l.layers) walk(l.layers);
    }
  };
  walk(s.layers);
  take('#camera', s.camera.motions);
  return out;
}

/* --- the rows --- */
// A row of the sheet: a layer's, the camera's, an effect's or a bone's (`holder`, `part`), which show the keys of all
// the tracks under them in one line, or a value's (`track`). Each says the tracks whose keys it shows.
export interface SheetRow {
  key: string;
  kind: 'holder' | 'part' | 'track';
  depth: number;
  label: string;
  holder: string;     // the layer, '#camera'
  of: TrackRef[];
  auto?: boolean;     // of a layer's, an effect's or a bone's row: something under it moves without keys
  ref?: TrackRef;     // of a value's row, what it is: its track, whether or not it has keys (then `of` has it too)
  autos?: Auto[];     // and what moves it without keys
  open?: boolean;     // a holder's or a part's: whether the rows under it show
  added?: boolean;    // a track that adds to what sets its property
  muted?: boolean;    // such a track the project has muted
  bone?: BoneAt;      // a bone's part, or a chain's with its first
  clip?: string;      // the clip a track is in
  made?: boolean;     // a chain's physics, the row of all the tracks it has made or one of those, which are its own
}
// The row of what a chain's physics has made is folded until it is opened: a track of every bone, worked out from the rest.
// Other rows are open until they are folded (TrackNames.tsx).
export const beginsFolded = (key: string) => key.startsWith('m:');
export interface Names {
  holder: (id: string) => string;
  property: (id: string, property: string) => string;
  effect: (layer: string, effect: string) => string;
  bone: (layer: string, bone: string) => string;  // a bone, a chain or a shape of its rig
  track: (id: string, track: string) => string;   // an additive track
  physics: () => string;                          // what a chain's physics has made
}
export const trackKey = (t: TrackRef) => `${t.id === '' ? '#camera' : t.id}|${t.property}|${t.track ?? ''}`;

// The layers that have something moving, as the list of layers shows them (the topmost first, a group before what it
// holds), and the camera last; with `clip`, those that have tracks in it.
export function animated(s: ProjectScene, clip = ''): string[] {
  const has = new Set(lanesOf(s).filter(t => !clip || t.track?.motion.clip === clip).map(t => (t.ref.id.includes('/') ? t.ref.id.slice(0, t.ref.id.indexOf('/')) : t.ref.id)));
  const out: string[] = [];
  const walk = (layers: SceneLayer[]) => {
    for (const l of [...layers].reverse()) {
      if (has.has(l.id)) out.push(l.id);
      if (l.layers) walk(l.layers);
    }
  };
  walk(s.layers);
  if (has.has('#camera')) out.push('#camera');
  return out;
}
// What is shown for the layers selected: each, and inside a group each layer in it that has tracks.
export function shownFor(s: ProjectScene, selected: string[]): string[] {
  const out: string[] = [], all = animated(s);
  for (const id of selected) {
    if (out.includes(id)) continue;
    out.push(id);
    const group = id !== '#camera' ? findIn(s.layers, id) : undefined;
    if (group?.layers) {
      const inner = new Set<string>();
      const walk = (layers: SceneLayer[]) => layers.forEach(l => { inner.add(l.id); if (l.layers) walk(l.layers); });
      walk(group.layers);
      for (const a of all) if (inner.has(a) && !out.includes(a)) out.push(a);
    }
  }
  return out;
}

// Which rows are folded, by their keys: a set of them will do.
export type Folded = Pick<ReadonlySet<string>, 'has'>;
// The rows for these holders, in that order; what is in `closed` (by row key) shows its own row only. With `clip`, of
// the tracks in it alone.
export function sheetRows(s: ProjectScene, holders: string[], closed: Folded, names: Names, clip = ''): SheetRow[] {
  const byLayer = new Map<string, Lane[]>(), rows: SheetRow[] = [];
  // Of what is in the clip, the lanes it is under stay as headings.
  const lanes = lanesOf(s), within = (l: Lane) => l.track?.motion.clip === clip, kept = new Map<Lane, Lane>();
  lanes.forEach((l, n) => {
    if (!clip) kept.set(l, l);
    if (!clip || !within(l)) return;
    for (let i = n, under = l.under + 1; i >= 0 && under > 0; i--) {
      if (lanes[i].under >= under) continue;
      under = lanes[i].under;
      if (!kept.has(lanes[i])) kept.set(lanes[i], within(lanes[i]) ? lanes[i] : { ...lanes[i], track: null, autos: [] });
    }
  });
  for (const given of lanes) {
    const l = kept.get(given);
    if (!l) continue;
    const slash = l.ref.id.indexOf('/'), layer = slash > 0 ? l.ref.id.slice(0, slash) : l.ref.id, list = byLayer.get(layer);
    if (list) list.push(l);
    else byLayer.set(layer, [l]);
  }
  const keyed = (lanes: Lane[]) => lanes.filter(l => l.track).map(l => l.ref), moved = (lanes: Lane[]) => lanes.some(l => l.autos.length > 0);
  for (const holder of holders) {
    const camera = holder === '#camera', layer = camera ? undefined : findIn(s.layers, holder);
    if (!camera && !layer) continue;
    const mine = byLayer.get(holder) ?? [];
    const key = 'h:' + holder, open = !closed.has(key);
    rows.push({ key, kind: 'holder', depth: 0, label: names.holder(holder), holder, of: keyed(mine), auto: moved(mine), open });
    if (!open) continue;
    const track = (t: Lane, depth: number): SheetRow => ({
      key: 't:' + trackKey(t.ref), kind: 'track', depth: depth + t.under, holder, ref: t.ref, of: t.track ? [t.ref] : [], added: !!t.ref.track,
      ...(mutedTrack(s, t.ref.track) ? { muted: true } : {}),
      ...(t.autos.length ? { autos: t.autos } : {}), ...(t.track?.motion.clip ? { clip: t.track.motion.clip } : {}),
      label: t.ref.track ? names.track(t.ref.id, t.ref.track) : names.property(t.ref.id, t.ref.property),
    });
    const effects = layer?.effects ?? [];
    // What a lane is of: the value it moves, or for an additive track's weight the one that the track adds to.
    const valueOf = ({ ref }: Lane) => {
      const of = weightOf(ref.property);
      return (of && motionsOf(s, ref.id).find(m => m.id === of && m.add === 'true')?.property) || ref.property;
    };
    const effectOf = (t: Lane) => (t.ref.id === holder ? effects.find(e => valueOf(t).startsWith(e.id + '.')) : undefined);
    // Its own properties, then each effect's, then the bones', then each shape's.
    for (const t of mine) if (t.ref.id === holder && !effectOf(t)) rows.push(track(t, 1));
    for (const e of effects) {
      const its = mine.filter(t => effectOf(t) === e);
      if (!its.length) continue;
      const k = `p:${holder}|${e.id}`, o = !closed.has(k), label = names.effect(holder, e.id);
      rows.push({ key: k, kind: 'part', depth: 1, label, holder, of: keyed(its), auto: moved(its), open: o });
      // Under the effect's own row, its values go by their names alone.
      if (o) its.forEach(t => { const r = track(t, 2); if (r.label.startsWith(label + ' · ')) r.label = r.label.slice(label.length + 3); rows.push(r); });
    }
    // Its bones as they hang from one another: a chain, then what sways the whole of it, what its physics has made, each of
    // its bones, and the chains that hang from them. One that has no track nor leads to any is left out.
    const chains = layer ? s.rigs?.[layer.attributes.rig] ?? [] : [], placed = new Set<string>();
    const ofBone = (c: BoneChain, at: number) => mine.filter(t => t.ref.id === `${holder}/${boneKey(c.id, at)}` && !(at === 0 && ofSway(t)));
    const ofSway = (t: Lane) => t.ref.property === SWAY || valueOf(t).startsWith('sway.');
    const swayOf = (c: BoneChain) => mine.filter(t => t.ref.id === `${holder}/${boneKey(c.id, 0)}` && ofSway(t));
    const part = (label: string, k: string, depth: number, its: Lane[], bone: BoneAt, more: Partial<SheetRow> = {}): boolean => {
      const o = !closed.has(k);
      rows.push({ key: k, kind: 'part', depth, label, holder, of: keyed(its), auto: moved(its), open: o, bone, ...more });
      return o;
    };
    // The tracks a chain's physics has made, one of each bone, with what moves their weights: on a row together rather than
    // under every bone's rotation, where a head of hair would be dozens of rows that nobody edits one by one.
    const madeOf = (c: BoneChain) => {
      const ids = new Set(s.physics?.[`${holder}/${boneKey(c.id, 0)}`]?.tracks ?? []);
      return (t: Lane) => ids.has(t.ref.track ?? weightOf(t.ref.property) ?? '');
    };
    // Without them, a value that had no other tracks is no row.
    const without = (its: Lane[], made: (t: Lane) => boolean) =>
      its.filter(t => !made(t)).filter((t, n, left) => t.under || t.track || t.autos.length || (left[n + 1]?.under ?? 0) > 0);
    const under = (c: BoneChain): Lane[] => [...swayOf(c), ...bonesIn(c).flatMap(at => ofBone(c, at)), ...hanging(c.id).flatMap(under)];
    const bonesIn = (c: BoneChain) => Array.from({ length: countOf(c) }, (_, at) => at), hanging = (on: string) => chains.filter(c => c.on === on);
    const chainRows = (c: BoneChain, depth: number) => {
      const its = under(c);
      if (!its.length) return;
      its.forEach(t => placed.add(t.ref.id));
      if (!part(names.bone(holder, c.id), `c:${holder}/${c.id}`, depth, its, { chain: c.id, at: 0 })) return;
      swayOf(c).forEach(t => rows.push(track(t, depth + 1)));
      const isMade = madeOf(c), made = bonesIn(c).flatMap(at => ofBone(c, at)).filter(isMade);
      if (made.length && part(names.physics(), `m:${holder}/${c.id}`, depth + 1, made, { chain: c.id, at: 0 }, { made: true, ...(made.every(t => !t.ref.track || mutedTrack(s, t.ref.track)) ? { muted: true } : {}) }))
        for (const t of made) rows.push({ ...track(t, depth + 1), made: true, ...(t.ref.track ? { label: names.bone(holder, t.ref.id.slice(holder.length + 1)) } : {}) });
      for (const at of bonesIn(c)) {
        const own = without(ofBone(c, at), isMade);
        if (!own.length) continue;
        // The only bone of a chain is the chain.
        if (countOf(c) === 1) own.forEach(t => rows.push(track(t, depth + 1)));
        else if (part(names.bone(holder, boneKey(c.id, at)), `p:${holder}/${boneKey(c.id, at)}`, depth + 1, own, { chain: c.id, at })) own.forEach(t => rows.push(track(t, depth + 2)));
      }
      hanging(c.id).forEach(x => chainRows(x, depth + 1));
    };
    hanging('').forEach(c => chainRows(c, 1));
    // The shapes, and any bone the chains do not have.
    const bones = [...new Set(mine.filter(t => t.ref.id !== holder && !placed.has(t.ref.id)).map(t => t.ref.id))];
    for (const b of bones) {
      const its = mine.filter(t => t.ref.id === b), k = `p:${b}`, o = !closed.has(k);
      rows.push({ key: k, kind: 'part', depth: 1, label: names.bone(holder, b.slice(holder.length + 1)), holder, of: keyed(its), auto: moved(its), open: o });
      if (o) its.forEach(t => rows.push(track(t, 2)));
    }
  }
  return rows;
}

// The rows a row is under, the nearest last.
export function rowsOver(rows: SheetRow[], at: number): SheetRow[] {
  const over: SheetRow[] = [];
  for (let i = at - 1, depth = rows[at]?.depth ?? 0; i >= 0 && depth > 0; i--) {
    if (rows[i].depth >= depth) continue;
    depth = rows[i].depth;
    over.unshift(rows[i]);
  }
  return over;
}

// Of rows with nothing folded, those that are called by every word of `query`, each with the rows it is under and those
// under it; a value's is also found by what it is of ("glow strength").
export function foundRows(rows: SheetRow[], query: string): SheetRow[] {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  if (!words.length) return rows;
  const keep = new Set<number>(), over: number[] = [];
  rows.forEach((row, i) => {
    over.length = row.depth;
    over[row.depth] = i;
    const path = over.map(n => rows[n].label).join(' ').toLowerCase();
    if (words.every(w => path.includes(w))) over.forEach(n => keep.add(n));
  });
  return rows.filter((_, i) => keep.has(i));
}

/* --- keys selected --- */
// By track, the times of its keys that are selected, as written (its own time).
export type Selection = Map<string, { ref: TrackRef; at: number[] }>;
export const isSelected = (sel: Selection, ref: TrackRef, at: number) => !!sel.get(trackKey(ref))?.at.some(a => Math.abs(a - at) < KEY_APART);
export function selectKeys(sel: Selection, keys: { ref: TrackRef; at: number }[], how: 'only' | 'add' | 'toggle' | 'remove'): Selection {
  const out: Selection = how === 'only' ? new Map() : new Map([...sel].map(([k, v]) => [k, { ref: v.ref, at: [...v.at] }]));
  for (const { ref, at } of keys) {
    const k = trackKey(ref), was = out.get(k), has = !!was?.at.some(a => Math.abs(a - at) < KEY_APART);
    if (how === 'remove' || (how === 'toggle' && has)) {
      if (was) was.at = was.at.filter(a => Math.abs(a - at) >= KEY_APART);
      if (was && !was.at.length) out.delete(k);
    } else if (!has) {
      if (was) was.at.push(at);
      else out.set(k, { ref, at: [at] });
    }
  }
  for (const v of out.values()) v.at.sort((a, b) => a - b);
  return out;
}
export const selectedCount = (sel: Selection) => [...sel.values()].reduce((n, v) => n + v.at.length, 0);
export const keysOfSelection = (sel: Selection): KeysOf[] => [...sel.values()].map(v => ({ ...v.ref, at: v.at }));
// What is left of a selection once the scene has changed: the keys still there, each matched to the nearest one
// within `near` seconds of where it was expected (`moved` says where).
export function keepSelection(sel: Selection, s: ProjectScene, moved: (ref: TrackRef, at: number) => number = (_, a) => a, near = KEY_APART): Selection {
  const out: Selection = new Map(), tracks = tracksByKey(s);
  for (const [k, v] of sel) {
    const t = tracks.get(k);
    if (!t) continue;
    const ats = (t.motion.keys ?? []).map(x => +x.at), kept: number[] = [];
    for (const a of v.at) {
      const want = moved(v.ref, a);
      let best = -1, d = near;
      ats.forEach((x, i) => { if (Math.abs(x - want) <= d) { d = Math.abs(x - want); best = i; } });
      if (best >= 0 && !kept.includes(ats[best])) kept.push(ats[best]);
    }
    if (kept.length) out.set(k, { ref: t.ref, at: kept.sort((a, b) => a - b) });
  }
  return out;
}

// Where a key moved by a drag lands, as the native side places it (sceneedit.cpp MoveKeys): scaled about `pivot`,
// shifted by `by`, within its run, which is from `low` to `length`.
export const movedTo = (at: number, by: number, scale: number, pivot: number, length: number, low = 0) =>
  Math.min(length, Math.max(low, pivot + (at - pivot) * scale + by));

// How far keys may be moved together (sceneedit.cpp MoveKeys holds them as a wall holds a drag): by no more than keeps
// every one of them within its track's run, each given with the times of its keys and its run's length (and, along an
// input, its low end).
export function shiftRoom(tracks: { at: number[]; length: number; low?: number }[]): [number, number] {
  let low = -Infinity, high = Infinity;
  for (const t of tracks) {
    if (!t.at.length) continue;
    low = Math.max(low, (t.low ?? 0) - Math.min(...t.at));
    high = Math.min(high, t.length - Math.max(...t.at));
  }
  return [Math.min(0, low) || 0, Math.max(0, high)];  // || 0: no -0
}
// And scaled about each track's `pivot` by no more than keeps them in it.
export function scaleRoom(tracks: { at: number[]; length: number; pivot: number; low?: number }[]): number {
  let most = Infinity;
  for (const t of tracks)
    for (const a of t.at) {
      if (a > t.pivot + 1e-9) most = Math.min(most, (t.length - t.pivot) / (a - t.pivot));
      else if (a < t.pivot - 1e-9) most = Math.min(most, (t.pivot - (t.low ?? 0)) / (t.pivot - a));
    }
  return Math.max(1, most);
}

// The least they may be scaled by, so that no two come nearer than keys may be.
export function scaleLeast(tracks: { at: number[] }[]): number {
  let least = 0;
  for (const { at } of tracks) {
    const list = [...at].sort((a, b) => a - b);
    for (let i = 1; i < list.length; i++) if (list[i] > list[i - 1]) least = Math.max(least, KEY_APART / (list[i] - list[i - 1]));
  }
  return Math.min(1, least);
}
// A scene's tracks by what they are called, worked out once for each scene there is.
const byKey = new WeakMap<ProjectScene, Map<string, Track>>();
export function tracksByKey(s: ProjectScene): ReadonlyMap<string, Track> {
  let m = byKey.get(s);
  if (!m) byKey.set(s, m = new Map(tracksOf(s).map(t => [trackKey(t.ref), t])));
  return m;
}

/* --- where something dragged lands --- */
// The moment `t` of what the timeline shows taken to the nearest of `marks` (other keys, the playhead) within `near`
// of it, else to `frame(t)` where dragging goes by frames. `on`: the mark it landed on.
export function landed(t: number, near: number, marks: readonly number[], frame?: (t: number) => number): { t: number; on: number | null } {
  // Sorted: the nearest is one of the two around it.
  let lo = 0, hi = marks.length;
  while (lo < hi) {
    const mid = (lo + hi) >> 1;
    if (marks[mid] < t) lo = mid + 1;
    else hi = mid;
  }
  let best: number | null = null;
  for (const m of [marks[lo - 1], marks[lo]]) if (m !== undefined && Math.abs(m - t) <= near && (best === null || Math.abs(m - t) < Math.abs(best - t))) best = m;
  return best !== null ? { t: best, on: best } : { t: frame ? frame(t) : t, on: null };
}

/* --- copied keys --- */
// Keys copied: each track's, with times from the earliest of them all, their values and eases as written.
export interface Copied { holder: string; tracks: { ref: TrackRef; keys: CopiedKey[] }[] }
type CopiedKey = { at: number; value: string; ease?: Ease; bezier?: string; handles?: string };
// `automatic`: the keys of a track that run on by themselves though they have handles written (loops.ts).
export function copyKeys(sel: Selection, s: ProjectScene, automatic: (t: Track) => ReadonlySet<number> = () => new Set()): Copied | null {
  const tracks = tracksByKey(s), out: Copied['tracks'] = [];
  let first = Infinity;
  for (const v of sel.values()) {
    const t = tracks.get(trackKey(v.ref));
    if (!t) continue;
    const auto = automatic(t);
    const keys: CopiedKey[] = (t.motion.keys ?? []).filter(k => v.at.some(a => Math.abs(a - +k.at) < KEY_APART))
      .map(k => (auto.has(+k.at) ? { at: +k.at, value: k.value, ease: 'auto' } : { at: +k.at, value: k.value, ...(k.ease ? { ease: k.ease as Ease } : {}), ...(k.bezier ? { bezier: k.bezier } : {}), ...(k.handles ? { handles: k.handles } : {}) }));
    if (!keys.length) continue;
    first = Math.min(first, keys[0].at);
    out.push({ ref: v.ref, keys });
  }
  if (!out.length) return null;
  out.forEach(t => t.keys.forEach(k => { k.at = +(k.at - first).toFixed(4); }));
  const holders = [...new Set(out.map(t => (t.ref.id.includes('/') ? t.ref.id.slice(0, t.ref.id.indexOf('/')) : t.ref.id || '#camera')))];
  return { holder: holders.length === 1 ? holders[0] : '', tracks: out };
}
// Copied keys put on the tracks they came from, or, where they all came from one layer and `onto` is another,
// on that one's same properties; from `at(track)` (the playhead in each track's own time) on.
export function pasted(c: Copied, onto: string | null, at: (ref: TrackRef) => number | null): { ref: TrackRef; key: CopiedKey }[] {
  const out: { ref: TrackRef; key: CopiedKey }[] = [];
  const other = c.holder && onto && onto !== c.holder && onto !== '#camera' && c.holder !== '#camera';
  for (const t of c.tracks) {
    // An additive track is its layer's own: on another it is one that is not there yet, which whoever pastes makes.
    const ref: TrackRef = other ? { ...t.ref, id: onto! + t.ref.id.slice(c.holder.length) } : t.ref;
    const from = at(ref);
    if (from === null) continue;
    for (const k of t.keys) out.push({ ref, key: { ...k, at: +(from + k.at).toFixed(4) } });
  }
  return out;
}

/* --- the sheet's time and pixels --- */
// What part of the scene's time shows: from `from`, `span` seconds across `width` pixels.
export interface View { from: number; span: number; width: number }
export const xOf = (v: View, t: number) => ((t - v.from) / v.span) * v.width;
export const tOf = (v: View, x: number) => v.from + (x / Math.max(1, v.width)) * v.span;
// What the ruler shows unless it is zoomed: the main timeline, `length` seconds, and `beyond` of it past its end, never
// more however long the clock has played. Where the clock plays on past the end without coming round to the start, the
// stretch as long as the main timeline that moment `t` is in, each in its turn.
export function rulerView(t: number, length: number, loop: boolean, beyond: number): { from: number; span: number } {
  const span = length * (1 + beyond);
  return { from: loop || t <= span ? 0 : Math.floor(t / length) * length, span };
}
// Zoomed by `by` (above 1 nearer) about the moment under x, never before 0 nor less than a tenth of a second across.
export function zoomed(v: View, by: number, x: number, most: number): View {
  const at = tOf(v, x), span = Math.min(most, Math.max(0.1, v.span / by));
  const from = Math.max(0, at - (x / Math.max(1, v.width)) * span);
  return { ...v, from, span };
}
