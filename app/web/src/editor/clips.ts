// Clips and the tracks in them, as plain data: what a new clip is to be for the tracks put into it, and the edits that
// put tracks into a clip, take them out, and delete a clip. A track goes from one run of time to another with its keys
// at the moments they were at where they fit there, so that what moves goes on moving when it did: from the main
// timeline into a clip, to where the clip's first run is then; out of a clip, to where that run was. Nothing here sends
// anything; keying.ts and the timeline's menus do.
import type { ProjectScene, SceneClip } from '../types';
import type { Edit, Values } from './scene';
import { alongOf, clipRun, isInput, keysOfMotion, mainRun, passesIn, type Along, type Run } from './sheet';
import { clipAdd, clipRemove, keysMove, trackClip, tracksOf, type Track } from './tracks';

const to4 = (n: number) => +n.toFixed(4);
const times = (t: Track) => (t.motion.keys ?? []).map(k => +k.at);
export const tracksIn = (s: ProjectScene, clip: string) => tracksOf(s).filter(t => t.motion.clip === clip);
// When a run first begins on the scene's time.
export const firstStart = (r: Run) => passesIn(r, 0, Infinity, 1)[0]?.start ?? 0;

// What a track's keys run along, as one word for those that run along the same.
const runOf = (t: Track) => (t.motion.clip ? 'clip:' + t.motion.clip : t.motion.by ? 'by:' + t.motion.by : t.motion.duration && +t.motion.duration > 0 ? `own:${t.ref.id}|${t.ref.property}|${t.ref.track ?? ''}` : 'main');

// Puts tracks into the clip `clip` ('' for the main timeline), whose keys run along `target`. Those that came from the
// same run are moved together. Between seconds, their keys keep the moments they are at; where those are outside the
// target's first run, they begin at its start, as far apart as they were, or closer where it is too short for them. To
// and from an input they are spread over it, from its lowest to its highest.
export function putInto(tracks: Track[], clip: string, target: Along, s: ProjectScene): Edit[] {
  const out: Edit[] = [], groups = new Map<string, Track[]>();
  for (const t of tracks) {
    const of = runOf(t);
    if (of === (clip ? 'clip:' + clip : 'main')) continue;
    groups.set(of, [...(groups.get(of) ?? []), t]);
  }
  for (const list of groups.values()) {
    const from = alongOf(list[0], s), into = (fit: boolean) => list.map(t => trackClip(t.ref, clip, fit));
    if (isInput(from) || isInput(target)) {
      out.push(...into(true));
      continue;
    }
    const all = list.flatMap(times), first = Math.min(...all), last = Math.max(...all), keys = list.map(t => ({ ...t.ref, at: times(t) }));
    // How much later on its new run a key is at the same moment.
    const same = to4(firstStart(from) - firstStart(target));
    if (first + same >= -1e-6 && last + same <= target.length + 1e-6) {
      // Moved where there is room for it: on the longer side of the change.
      if (!same) out.push(...into(false));
      else if (same > 0) out.push(...into(false), keysMove(keys, { by: same }));
      else out.push(keysMove(keys, { by: same }), ...into(false));
    } else {
      const scale = last > first ? Math.min(1, target.length / (last - first)) : 1;
      out.push(keysMove(keys, { by: -first, scale, pivot: first }), ...into(false));
    }
  }
  return out;
}
// The run of a clip of the scene, or of the main timeline.
export function targetOf(s: ProjectScene, clip: string): Along {
  const c = s.clips.find(x => x.id === clip);
  return c ? clipRun(c) : mainRun(s.length);
}
export const moveInto = (tracks: Track[], clip: string, s: ProjectScene): Edit[] => putInto(tracks, clip, targetOf(s, clip), s);

// What a clip made for these tracks is. Made of the main timeline's, it moves nothing: keys that begin and end alike are
// a run as long as they take, which begins when they did and comes round as often as the main timeline does; other keys
// keep the whole of its length. Made of tracks in one clip already, it is as that is.
export function clipFor(tracks: Track[], s: ProjectScene): SceneClip {
  const clip: SceneClip = { id: '', name: '' }, runs = new Set(tracks.map(runOf)), main = s.length || 12;
  if (!tracks.length) return { ...clip, length: '1' };
  const along = alongOf(tracks[0], s);
  if (runs.size === 1 && !runs.has('main')) {
    if (isInput(along)) return { ...clip, by: along.input };
    const gap = along.gapMax > 0 ? { gap: along.gapMin === along.gapMax ? String(along.gapMin) : `${along.gapMin}-${along.gapMax}` } : {};
    return { ...clip, length: String(along.length), ...(along.repeat !== 'loop' ? { repeat: along.repeat } : {}), ...(along.delay ? { delay: String(along.delay) } : {}), ...gap };
  }
  if (runs.size === 1) {
    const all = tracks.flatMap(times), first = Math.min(...all), last = Math.max(...all), length = to4(last - first);
    const returns = tracks.every(t => {
      const k = keysOfMotion(t.motion, s), a = k[0], b = k.at(-1);
      return !!a && !!b && a.v.every((v, i) => Math.abs(v - (b.v[i] ?? 0)) < 1e-6);
    });
    if (returns && length >= 0.01 && length < main - 1e-6) return { ...clip, length: String(length), ...(first > 0 ? { delay: String(to4(first)) } : {}), gap: String(to4(main - length)) };
  }
  return { ...clip, length: String(main) };
}
// The clip and its tracks; `id` is the one it is given (scene.ts nextId).
export function makeClip(tracks: Track[], id: string, s: ProjectScene): Edit[] {
  const { id: _, name: __, ...values } = clipFor(tracks, s);
  return [clipAdd(values as Values), ...putInto(tracks, id, clipRun({ ...values, id, name: '' }), s)];
}

// Deletes a clip. Its tracks go back to the main timeline, at the moments its first run had them: nothing that was
// animated is lost with it, and the tracks can be deleted as any others can.
export const deleteClip = (clip: string, s: ProjectScene): Edit[] => [...moveInto(tracksIn(s, clip), '', s), clipRemove(clip)];

/* --- how often a clip comes round --- */
// Without rests it plays once, over and over, or there and back; with them, each run plays once and rests a time from
// `min` to `max`, whichever of the first two it says.
export interface Rests { min: number; max: number }
export function restsOf(c: SceneClip): Rests {
  const r = clipRun(c);
  return isInput(r) ? { min: 0, max: 0 } : { min: r.gapMin, max: r.gapMax };
}
export const restsText = (r: Rests) => (r.max <= 0 ? null : r.min === r.max ? String(to4(r.max)) : `${to4(r.min)}-${to4(r.max)}`);
export const repeatOf = (c: SceneClip): 'loop' | 'bounce' | 'once' => (c.repeat === 'bounce' ? 'bounce' : c.repeat === 'once' && restsOf(c).max <= 0 ? 'once' : 'loop');
