// The time of the open project's stage: the moment of its scene that the stage's frames are drawn at, in
// seconds. It plays, at a speed, or is held at one moment, which it is taken to by dragging the time strip
// (Timeline.tsx), by stepping a frame at a time, or by going back to the start. A scene's frame is the same
// for the same moment whenever it is drawn, so a moment held shows exactly what playing shows there.
//
// Kept apart from the page's state, as the bone tool is (bonetool.ts), and outside the stage's components:
// selecting, editing, resizing the window or folding a column leave it where it is, and an edit made while it
// is held is drawn at the moment held. Another project starts again at 0, playing.
//
// A tool that paints on the picture or moves its points holds it while it is in use (toolhold.ts), so that the
// picture does not drift under the brush as the camera or the layer moves: taken while it plays, the stage stays at
// the moment it was taken at, and plays on from where it is when the tool is put away. Play pressed meanwhile plays,
// and then it is left as the person has it.
import { useSyncExternalStore } from 'react';
import type { FrameClock } from '../media';

// Frames a second that stepping and dragging keep to, as the project's timeline is set; playing goes on between them.
export const FRAMES = 30;
export const RATES = [24, 30, 60];
export const SPEEDS = [0.25, 0.5, 1, 2];

interface Clock {
  project: string;
  playing: boolean;
  at: number;      // the moment at `since` while playing; the moment held otherwise
  since: number;   // performance.now() when it was last set
  speed: number;
  reach: number;   // the furthest moment it has been taken to or played to since the start
  from: number;    // where it starts, and what it comes round to: 0, or where a run of the clip open begins (clipview.ts)
  loop: number;    // how long after that it comes round while playing, and is taken to at most; 0 for never
  tool: string;    // the tool in use that holds it, '' for none
  rate: number;    // frames a second
  resume: boolean; // whether it plays again when that tool is put away: it was playing when the tool was taken
}
let clock: Clock = { project: '', playing: true, at: 0, since: performance.now(), speed: 1, reach: 0, from: 0, loop: 0, tool: '', resume: false, rate: FRAMES };
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
function set(change: Partial<Clock>) {
  clock = { ...clock, ...change };
  listeners.forEach(f => f());
}

// The moment now, in seconds.
export function stageTime() {
  let t = clock.playing ? clock.at + ((performance.now() - clock.since) / 1000) * clock.speed : clock.at;
  if (clock.loop > 0 && clock.playing && t >= clock.from + clock.loop) t = clock.from + ((t - clock.from) % clock.loop);
  if (t > clock.reach) clock.reach = t;
  return t;
}
export const stageLoop = () => clock.loop;
export const stageHeld = () => !clock.playing;
export const stageSpeed = () => clock.speed;
export const stageReach = () => Math.max(clock.reach, stageTime());

// The project the stage shows: another one than before starts at 0, playing at the usual speed, or held there until a
// tool that holds it is put away.
export function stageFor(project: string) {
  if (project !== clock.project) {
    const { loop, tool } = clock;
    clock = { project, playing: !tool, at: 0, since: performance.now(), speed: 1, reach: 0, from: 0, loop, tool, resume: !!tool, rate: ratesKept()[project] ?? FRAMES };
  }
}
// How many frames a second the timeline of a project goes by is how its author works, not part of the theme: it is kept
// on this computer, by project, where it is not the usual.
const RATES_KEPT = 'editor.frames';
function ratesKept(): Record<string, number> {
  try {
    const kept = JSON.parse(globalThis.localStorage?.getItem(RATES_KEPT) ?? '{}');
    return Object.fromEntries(Object.entries(kept ?? {}).filter((e): e is [string, number] => RATES.includes(e[1] as number)));
  } catch {
    return {};
  }
}
export const frameRate = () => clock.rate;
export function setFrameRate(rate: number) {
  if (!RATES.includes(rate) || rate === clock.rate) return;
  const { [clock.project]: _, ...others } = ratesKept();
  globalThis.localStorage?.setItem(RATES_KEPT, JSON.stringify(rate === FRAMES ? others : { ...others, [clock.project]: rate }));
  set({ rate });
}
// Played round `seconds` from `from`, and taken no further than that; or, with 0, played on for ever.
export function loopStage(seconds: number, from = 0) {
  if (seconds === clock.loop && from === clock.from) return;
  const t = stageTime();
  set({ from, loop: seconds, at: seconds > 0 ? Math.max(from, Math.min(t, from + seconds)) : t, since: performance.now() });
}
// Has the moment shown asked for again, where something else that it is drawn with has changed.
export const askStage = () => listeners.forEach(f => f());

// Played or held by the person: a tool that holds it no longer plays it again when it is put away.
export function playStage(on: boolean) {
  if (on === clock.playing) return;
  set({ playing: on, at: stageTime(), since: performance.now(), resume: false });
}
// Held while `tool` is in use, '' once none is. Taken while it plays, it stays at the moment it was taken at; put
// away, it plays on from where it is then, unless play or pause was pressed meanwhile. One such tool taken after
// another leaves it as it is.
export function holdStageFor(tool: string) {
  if (tool === clock.tool) return;
  if (tool && !clock.tool) set({ tool, resume: clock.playing, playing: false, at: stageTime(), since: performance.now() });
  else if (tool) set({ tool });
  else set({ tool: '', resume: false, ...(clock.resume && !clock.playing ? { playing: true, since: performance.now() } : {}) });
}
// The tool that holds it, while that tool is what stopped it playing.
export const stageHeldFor = () => (!clock.playing && clock.resume ? clock.tool : '');
// The tool in use that holds it, whether it was playing or not; '' for none.
export const stageTool = () => clock.tool;
// Held at `t` (seconds, not before 0), or playing on from it when `play`.
export function seekStage(t: number, play = false) {
  const at = clock.loop > 0 ? Math.max(clock.from, Math.min(t, clock.from + clock.loop)) : Math.max(0, t);
  set({ playing: play, at, since: performance.now(), reach: at === 0 ? 0 : Math.max(clock.reach, at) });
}
// The nearest frame's moment to `t`.
export const onFrame = (t: number) => Math.max(0, Math.round(t * clock.rate) / clock.rate);
// `frames` frames on from the frame nearest the moment now (back where it is less than 0), held there.
export const stepStage = (frames: number) => seekStage((Math.round(stageTime() * clock.rate) + frames) / clock.rate);
// Back to the start, playing still if it was.
export const stageToStart = () => seekStage(clock.from, clock.playing);
export function setStageSpeed(speed: number) {
  if (speed > 0 && speed !== clock.speed) set({ speed, at: stageTime(), since: performance.now() });
}

// What the stage's frames are drawn at (media.tsx SceneFrames).
export const stageClock: FrameClock = { time: stageTime, held: stageHeld, subscribe: listen };

// For a component that shows whether it plays and at what speed; the moment itself changes every frame while
// playing and is read with stageTime.
const snapshot = () => clock;
export const useStageClock = () => useSyncExternalStore(listen, snapshot);

// A moment typed as timeText writes it, or as seconds alone, with as many decimals as given ("1:02.5",
// "62.5", "0:00:62.5"); null for what is not one.
export function readTime(text: string): number | null {
  const parts = text.trim().replace(/[：]/g, ':').split(':');
  if (parts.length > 3 || parts.some(p => !/^\d*\.?\d+$|^\d+\.$/.test(p.trim()))) return null;
  const t = parts.reduce((sum, p) => sum * 60 + Number(p), 0);
  return Number.isFinite(t) ? t : null;
}

// "mm:ss.cc": minutes, seconds and hundredths, cut rather than rounded, as a timecode is.
export function timeText(t: number) {
  const cs = Math.floor(Math.max(0, t) * 100 + 1e-6), m = Math.floor(cs / 6000), sec = Math.floor(cs / 100) % 60, hundredths = cs % 100;
  const two = (n: number) => String(n).padStart(2, '0');
  return `${two(m)}:${two(sec)}.${two(hundredths)}`;
}
