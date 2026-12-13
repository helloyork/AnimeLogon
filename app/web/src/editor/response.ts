// A value that follows an input (a measure of the sound, the time of day, a setting of the theme) as a curve: across,
// what the input is; up, what the value is there. Plain data, which ResponseCurve.tsx draws.
//
// The scene format writes one in two ways (common/include/animelogon/scenegraph.h). `<drive from to>` is two points and the
// straight line between them, at the ends of the input unless its `range` says where; `<keys by>` is any curve, the `at` of
// its keys being what the input is. Here both are keys. Written again, two keys with a straight line between them are a
// drive and anything else is keys; whatever of it has not changed is written as it was, to the letter: the number of a key
// that stayed, a setting in the place of a value, the range of a drive.
//
// The keys of the curve editor lie along the part of the input that is shown: 0 at its lowest, 1 at its highest, whatever
// the input counts in. So a key is as far from the next as a hand can tell for any input, and of two inputs the same
// curve is the same keys, as all an ease says is a part of the way between two keys (curves.ts).
import type { ProjectScene, SceneMotion } from '../types';
import { isSound } from './binding';
import { gridStep, scaled, shapeText, type CurveOp, type Handles } from './curves';
import { keyOf, numbers, spanOfInput, type Key } from './sheet';

type Settings = Pick<ProjectScene, 'settings'>;
type AsWritten = NonNullable<SceneMotion['keys']>[number];

// A key of one, and which of the keys as written it is.
export interface ResponseKey extends Key { was?: number }
// `motion` as the scene has it; the part of the input that shows, from `low` to `high`, which is all of it and any key of
// the curve past its ends; what the values are shown times (`factor`).
export interface Response { motion: SceneMotion; low: number; high: number; factor: number; keys: ResponseKey[] }

const rangeOf = (m: SceneMotion, s: Settings): [number, number] => {
  const own = m.range ? numbers(m.range) : [];
  return own.length === 2 ? [own[0], own[1]] : spanOfInput(m.by ?? '', s);
};
// The keys as the format would write them, of a drive too: from the input's lowest to its highest.
function keysWritten(m: SceneMotion, s: Settings): AsWritten[] {
  if (m.kind === 'keys') return m.keys ?? [];
  const [a, b] = rangeOf(m, s), ends = [{ at: String(a), value: m.from ?? '0' }, { at: String(b), value: m.to ?? '0' }];
  return a <= b ? ends : ends.reverse();
}
export function responseOf(motion: SceneMotion, s: Settings, factor = 1): Response {
  const keys = keysWritten(motion, s).map(k => keyOf(k, s)), [from, to] = spanOfInput(motion.by ?? '', s);
  const low = Math.min(from, ...keys.map(k => k.at)), high = Math.max(to, ...keys.map(k => k.at));
  return {
    motion, low, high, factor,
    keys: keys.map((k, was) => ({ ...k, was, at: (k.at - low) / (high - low), v: k.v.map(x => x * factor), ...(k.handles ? { handles: scaled(k.handles, factor) } : {}) })),
  };
}
// What the input is at a place across the curve, and back.
export const inputAt = (r: Pick<Response, 'low' | 'high'>, at: number) => r.low + at * (r.high - r.low);
export const placeOf = (r: Pick<Response, 'low' | 'high'>, input: number) => (input - r.low) / (r.high - r.low);

/* --- written again --- */
// A point of an input to a hundred-thousandth of what is shown of it.
function atText(at: number, span: number): string {
  return String(+at.toFixed(Math.min(8, Math.max(0, 5 - Math.floor(Math.log10(span))))) || 0);
}
const same = (a: number[] | undefined, b: number[] | undefined) => (a?.length ?? 0) === (b?.length ?? 0) && !a?.some((x, n) => Math.abs(x - b![n]) > 1e-9);

// The motion with these keys, which a change of `r` made of its own. `low` and `high` are what its values may be, as they
// are written.
export function responseWritten(r: Response, keys: ResponseKey[], s: Settings, { low = -Infinity, high = Infinity }: { low?: number; high?: number } = {}): SceneMotion {
  const { motion, factor } = r, source = keysWritten(motion, s);
  const list = keys.map((k): AsWritten => {
    const was = r.keys.find(x => x.was === k.was && k.was !== undefined), as = was && source[was.was!];
    const stays = was && k.ease === was.ease && same(k.bezier, was.bezier) && same(k.handles, was.handles);
    const { at: _a, value: _v, ...ease } = as ?? { at: '', value: '' };
    return {
      at: was && Math.abs(k.at - was.at) < 1e-9 ? as!.at : atText(inputAt(r, k.at), r.high - r.low),
      value: was && same(k.v, was.v) ? as!.value : String(+Math.min(high, Math.max(low, (k.v[0] ?? 0) / factor)).toFixed(5) || 0),
      ...(stays ? ease : { ...(k.ease && k.ease !== 'linear' ? { ease: k.ease } : {}), ...(k.ease === 'bezier' ? shapeText(k.handles ? { handles: k.handles as Handles } : { bezier: [0.25, 0.1, 0.25, 1].map((or, n) => k.bezier[n] ?? or) as [number, number, number, number] }, 1 / factor) : {}) }),
    };
  });
  const { kind, from: _f, to: _t, range, keys: _k, ...rest } = motion;
  if (list.length !== 2 || (list[0].ease ?? 'linear') !== 'linear' || motion.add === 'true') return { ...rest, kind: 'keys', keys: list };
  // A drive: over the range it had while its ends stay, over the whole of the input without one, and the same way round.
  const ends = kind === 'drive' && source.every((k, n) => k.at === list[n].at), [lowest, highest] = spanOfInput(motion.by ?? '', s);
  const whole = +list[0].at === lowest && +list[1].at === highest, back = !!range && numbers(range)[0] > numbers(range)[1];
  const [a, b] = back && (ends || !whole) ? [list[1], list[0]] : list;
  const over = ends ? range : whole ? undefined : `${a.at} ${b.at}`;
  return { ...rest, kind: 'drive', from: a.value, to: b.value, ...(over ? { range: over } : {}) };
}

// The same curve along another input: its keys as far along that as they were along this one. How smoothly the sound is
// followed stays from one measure of it to another, and is nothing other inputs have.
export function followedBy(motion: SceneMotion, by: string, s: Settings): SceneMotion {
  const [low, high] = spanOfInput(motion.by ?? '', s), [from, to] = spanOfInput(by, s), { smoothing, ...rest } = motion;
  const out: SceneMotion = { ...rest, by, ...(smoothing !== undefined && isSound(motion.by) && isSound(by) ? { smoothing } : {}) };
  if (low === from && high === to) return out;
  const moved = (at: number) => atText(from + ((at - low) / (high - low)) * (to - from), to - from);
  if (motion.range) out.range = numbers(motion.range).map(moved).join(' ');
  if (motion.keys) out.keys = motion.keys.map(k => ({ ...k, at: moved(+k.at) }));
  return out;
}

/* --- along the input --- */
// How far apart the points of an input are that a key dragged lands on, as a part of what is shown: five minutes of the
// day, a month, a step of a setting, a hundredth.
function stepOf(r: Response, s: Settings): number {
  const by = r.motion.by ?? '', [low, high] = spanOfInput(by, s), span = high - low;
  const step = by === 'clock.day' ? 1 / 288 : by === 'date.month' ? 1 : s.settings?.find(x => '$' + x.id === by)?.step ?? 0;
  return (step >= span / 1000 && step <= span / 2 ? step : span / 100) / (r.high - r.low);
}
export function landing(r: Response, s: Settings): { step: number; snap: (at: number) => number } {
  const step = stepOf(r, s), from = placeOf(r, spanOfInput(r.motion.by ?? '', s)[0]);
  return { step, snap: at => Math.min(1, Math.max(0, from + Math.round((at - from) / step) * step)) };
}
// The points of the input that are marked under the curve: quarters of the day and of a whole, months, else round numbers.
export function marksOf(r: Response, pixels: number): number[] {
  const by = r.motion.by ?? '', span = r.high - r.low;
  const every = by === 'clock.day' ? 0.25 : by === 'date.month' ? 3 : by.startsWith('$') ? gridStep(span, pixels, 56) : 0.25, from = by === 'date.month' ? 1 : 0;
  const out: number[] = [];
  for (let n = Math.ceil((r.low - from) / every - 1e-9); from + n * every <= r.high + 1e-9 && out.length < 50; n++) out.push(+(from + n * every).toFixed(8));
  return out;
}

/* --- of the curve editor --- */
// A change of the curve as it is to be kept: a key put into a straight stretch, or into one that holds, leaves that as it
// was, where the curve editor would begin an automatic curve at it; and a value dragged is one the panel could show, with
// `digits` places.
export function settledKeys(r: Response, op: CurveOp, after: ResponseKey[], digits: number): ResponseKey[] {
  if (op.kind === 'add') {
    const i = after.findIndex(k => Math.abs(k.at - op.at) < 1e-9), before = after[i - 1];
    if (i < 0 || after[i].ease === 'bezier') return after;
    const ease = before ? (before.ease === 'linear' || before.ease === 'step' ? before.ease : after[i].ease) : 'linear';
    return after.map((k, n) => (n === i ? { ...k, ease } : k));
  }
  if (op.kind !== 'move' || !op.dv) return after;
  return after.map(k => {
    const was = r.keys.find(x => x.was === k.was);
    return was && !same(was.v, k.v) ? { ...k, v: k.v.map(x => +x.toFixed(digits)) } : k;
  });
}
// Where the keys leave the most of the input between them: the middle of that.
export function emptiest(keys: Key[]): number {
  const at = [0, ...keys.map(k => k.at), 1];
  let best = 1;
  for (let n = 2; n < at.length; n++) if (at[n] - at[n - 1] > at[best] - at[best - 1] + 1e-9) best = n;
  return (at[best - 1] + at[best]) / 2;
}
