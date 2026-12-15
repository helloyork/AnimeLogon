// The clip open on the timeline, and where the playhead is on it: kept outside React as the stage's clock is
// (stageclock.ts), which it moves. With none open the timeline is the scene's main timeline, and its playhead the clock.
//
// A clip of seconds open is one of its runs on the scene's time: the clock is kept within that run, so that the stage,
// which is drawn at the clock's moment as ever, shows just what the clip does there; the playhead is where the clip is at
// that moment. Played without looping, the clock goes on past the run, and the playhead follows the clip through its rests
// and its next runs.
//
// A clip that follows an input (the time of day, waking) has no moments: its playhead is the input. While it is open the
// stage's frames are asked for with that in place of the real one (`stageAsks`, app/src/host_stage.cpp), and nothing of
// it is kept anywhere: left, the stage has the real one again. Play runs the playhead along the input, waking as fast as
// the theme wakes and a day in as many seconds as it has hours; the scene's own time goes on by itself beside it.
import { useSyncExternalStore } from 'react';
import { getState } from '../store';
import type { ProjectScene } from '../types';
import { scene } from './scene';
import { clipRun, isInput, localAt, openOf, passesIn, spanOfInput, type Open, type Run } from './sheet';
import { askStage, frameRate, loopStage, onFrame, playStage, readTime, seekStage, stageHeld, stageSpeed, stageTime, stageTool, stageToStart, stepStage, timeText } from './stageclock';

interface View {
  clip: string;      // '' for the main timeline
  pass: number;      // which of its runs the clock is kept in
  run: Run | null;   // and its runs, as the clock was last put in one
  back: number;      // the moment on the main timeline it was opened at
  value: number;     // an input's playhead, at `since` while it plays
  sweep: boolean;    // whether that plays
  since: number;
}
let view: View = { clip: '', pass: 0, run: null, back: 0, value: 0, sweep: false, since: 0 };
// Whether playing comes round to the start, of the main timeline or of the clip open. Kept as the timeline's is.
let loops = globalThis.localStorage?.getItem('editor.loop') !== 'off';
let length = 12;  // the main timeline's
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
function set(change: Partial<View>) {
  view = { ...view, ...change };
  listeners.forEach(f => f());
}
const snapshot = () => view;
export const useClipView = () => useSyncExternalStore(listen, snapshot);
export const openedClip = () => view.clip;

// The clip open, as the timeline shows its time; the same object while nothing of it changes.
let last: Open | null = null;
export function openNow(s: ProjectScene | null = scene()): Open | null {
  const o = view.clip && s ? openOf(s, view.clip, frameRate()) : null;
  if (o && last && o.clip === last.clip && o.low === last.low && o.high === last.high && o.input === last.input && o.step === last.step) return last;
  return (last = o);
}

/* --- the clock kept in a run --- */
// How near the ends of its run the clock is put: at its very end a run is at its start again.
const EDGE = 2e-5;
const secondsOf = (s: ProjectScene | null, clip: string): Run | null => {
  const c = s?.clips.find(x => x.id === clip), r = c && clipRun(c);
  return r && !isInput(r) ? r : null;
};
const lasts = (r: Run) => (r.repeat === 'bounce' ? 2 * r.length : r.length);
// When the n-th run of it begins; the only one, of one that plays once.
const startOf = (r: Run, n: number) => passesIn({ ...r, repeat: r.repeat === 'bounce' ? 'loop' : r.repeat, length: lasts(r) }, 0, Infinity, n + 1).at(-1)?.start ?? r.delay;
// The run that is on at `t` or began last before it; the first, before that.
function runAt(r: Run, t: number): number {
  const all = passesIn({ ...r, repeat: r.repeat === 'bounce' ? 'loop' : r.repeat, length: lasts(r) }, t - lasts(r) - r.gapMax * 2, t);
  return all.filter(p => p.start <= t + 1e-9).at(-1)?.n ?? 0;
}
// The scene's moment the clip's run has its time `u` at.
const momentOf = (r: Run, u: number) => startOf(r, loops ? view.pass : runAt(r, stageTime())) + Math.min(Math.max(u, EDGE), r.length - EDGE);
// The clock's way round: the run the clip open is kept in, or the main timeline.
function bound() {
  const r = view.run;
  if (r) loopStage(loops ? lasts(r) : 0, startOf(r, view.pass));
  else loopStage(loops ? length : 0);
}
export const looping = () => loops;
export function setLooping(on: boolean) {
  loops = on;
  globalThis.localStorage?.setItem('editor.loop', on ? 'on' : 'off');
  if (view.run && on) view = { ...view, pass: runAt(view.run, stageTime()) };
  bound();
  set({});
}

/* --- opened and left --- */
// Opens a clip: one of seconds at the run the clock is in, or the next that is over before the main timeline is, else
// the first; or at the `pass`-th. One that follows an input at what that is now.
export function openClip(clip: string, pass?: number) {
  const s = scene();
  if (!s || !openOf(s, clip)) return;
  if (view.clip === clip && pass === undefined) return;
  const back = view.clip ? view.back : stageTime(), run = secondsOf(s, clip), playing = !stageHeld();
  const by = openOf(s, clip)!.input;
  let n = pass ?? 0;
  if (run && pass === undefined) {
    const at = runAt(run, back), on = startOf(run, at);
    if (back >= on - EDGE && back < on + lasts(run)) n = at;
    else if (run.repeat !== 'once' || run.gapMax > 0) {
      const next = on > back ? at : at + 1;
      n = startOf(run, next) + lasts(run) <= (s.length || 12) + 1e-6 ? next : 0;
    }
  }
  set({ clip, pass: n, run, back, value: by ? realOf(by, s) : 0, sweep: false });
  bound();
  if (run) {
    const t = stageTime(), on = startOf(run, n);
    if (t <= on + EDGE || t >= on + lasts(run) - EDGE) seekStage(on + EDGE, playing);
  } else if (by) askStage();
}
// Back to the main timeline: at the moment the clip was at where that is on it, else where it was opened.
export function leaveClip() {
  if (!view.clip) return;
  const { run, back } = view, t = stageTime(), playing = !stageHeld();
  set({ clip: '', run: null, sweep: false });
  bound();
  if (run) seekStage(t <= length ? t : back, playing);
  else askStage();
}
// The scene has changed: the main timeline's length, the clip open, which may be gone; where its runs lie now, the
// clock stays at the same time of it.
export function followScene(s: ProjectScene) {
  length = s.length || 12;
  if (view.clip && !openOf(s, view.clip)) return leaveClip();
  const was = view.run, run = view.clip ? secondsOf(s, view.clip) : null;
  if (JSON.stringify(was) === JSON.stringify(run)) return bound();
  const u = was ? localAt(was, stageTime()) : 0, playing = !stageHeld(), by = openOf(s, view.clip)?.input ?? '';
  const pass = run && run.repeat === 'once' && run.gapMax <= 0 ? 0 : view.pass;
  // One that has come to follow an input, or seconds: the scene's time is its own again, or the clip's.
  set({ run, pass, sweep: false, ...(by && was ? { value: realOf(by, s) } : {}) });
  bound();
  if (run) seekStage(momentOf(run, Math.min(u, run.length)), playing);
  else if (was) seekStage(stageTime() <= length ? stageTime() : view.back, playing);
  askStage();
}

/* --- the playhead --- */
const near = (v: number) => +v.toFixed(4);
// What an input is on the stage with nothing held: the time of day and the month it is, a setting as it is by default,
// and not awake; null for one that is not known here.
export function inputReal(by: string, s: ProjectScene): number | null {
  const now = new Date(), set = by.startsWith('$') ? s.settings?.find(x => x.id === by.slice(1)) : undefined;
  if (by === 'clock.day') return near((now.getHours() * 60 + now.getMinutes()) / 1440);
  if (by === 'date.month') return now.getMonth() + 1;
  if (by === 'wake') return 0;
  return set && Number.isFinite(+set.default) ? +set.default : null;
}
// Where the playhead of a clip that follows one is put as it is opened.
function realOf(by: string, s: ProjectScene): number {
  const [low, high] = spanOfInput(by, s);
  return Math.min(high, Math.max(low, inputReal(by, s) ?? low));
}
// How long play takes along an input, in seconds.
const sweeps = (by: string) => (by === 'clock.day' ? 24 : by === 'wake' ? Math.max(0.1, getState().open?.wakeSeconds ?? 1) : 6);
function inputNow(o: Open): number {
  if (!view.sweep) return view.value;
  const v = view.value + (((performance.now() - view.since) / 1000) * stageSpeed() * (o.high - o.low)) / sweeps(o.input);
  return v <= o.high ? v : loops ? o.low + ((v - o.low) % (o.high - o.low)) : o.high;
}
// What the input `by` is on the stage while a clip that follows it is open; null for another, which is what it is.
export function inputHeld(by: string, s: ProjectScene | null = scene()): number | null {
  const o = openNow(s);
  return o && o.input === by ? near(inputNow(o)) : null;
}
// Where the playhead is on what the timeline shows, the main timeline or the clip open.
export function headNow(s: ProjectScene | null = scene()): number {
  const o = openNow(s);
  if (!o) return stageTime();
  if (o.input) return near(inputNow(o));
  return view.run ? near(localAt(view.run, stageTime())) : 0;
}
// Put at `v` and held there, or playing on from it.
export function seekHead(v: number, play = false) {
  const o = openNow();
  if (!o) return seekStage(v, play);
  const at = Math.min(o.high, Math.max(o.low, v));
  if (!o.input) return void (view.run && seekStage(momentOf(view.run, at), play));
  set({ value: at, since: performance.now(), sweep: play });
  if (play) run();
  else askStage();
}
export const headHeld = () => (openNow()?.input ? !view.sweep : stageHeld());
export function playHead(on: boolean) {
  const o = openNow();
  if (!o?.input) return playStage(on);
  if (on === view.sweep) return;
  // Played to its end without looping, it starts again.
  const at = near(inputNow(o));
  seekHead(on && !loops && at >= o.high ? o.low : at, on);
}
export function headToStart() {
  const o = openNow();
  if (!o) stageToStart();
  else seekHead(o.low, !headHeld());
}
// The nearest step of what the timeline shows: a frame, five minutes of the day, a hundredth of an input.
export function snapHead(v: number): number {
  const o = openNow();
  return !o ? onFrame(v) : Math.min(o.high, Math.max(o.low, o.low + Math.round((v - o.low) / o.step) * o.step));
}
export function stepHead(steps: number) {
  const o = openNow();
  if (!o) stepStage(steps);
  else seekHead(snapHead(snapHead(headNow()) + steps * o.step));
}

// While an input plays, the stage is asked for each moment of it where it is held and would not be by itself.
let frame = 0;
function run() {
  cancelAnimationFrame(frame);
  const next = () => {
    const o = openNow();
    if (!view.sweep || !o?.input) return;
    // A tool that holds the stage holds this too (stageclock.ts).
    if (stageTool()) return seekHead(inputNow(o));
    if (!loops && inputNow(o) >= o.high) return seekHead(o.high);
    if (stageHeld()) askStage();
    frame = requestAnimationFrame(next);
  };
  frame = requestAnimationFrame(next);
}
// What is added to what the stage's frames are asked for with: the input held, if one is.
export function stageAsks(): string {
  const o = openNow();
  return o?.input ? `&in=${encodeURIComponent(o.input)}:${inputNow(o).toFixed(6)}` : '';
}

/* --- in words --- */
const two = (n: number) => String(n).padStart(2, '0');
// A point of an input: the time of day, a share of the way, else the number.
export function inputText(by: string, v: number): string {
  if (by === 'clock.day') {
    const m = Math.round(v * 1440);
    return `${Math.floor(m / 60)}:${two(m % 60)}`;
  }
  return isShare(by) ? `${+(v * 100).toFixed(1)}%` : String(+v.toFixed(2));
}
export const isShare = (by: string) => !by.startsWith('$') && by !== 'clock.day' && by !== 'date.month';
// The same typed: "14:30", "14", "40%", "40"; null for what is not one.
export function readInput(by: string, text: string): number | null {
  const t = text.trim().replace(/[：]/g, ':').replace(/[％]/g, '%');
  if (by === 'clock.day') {
    const m = /^(\d{1,2})(?::(\d{1,2}))?$/.exec(t), h = m ? +m[1] : NaN, min = +(m?.[2] ?? 0);
    return m && min < 60 && h * 60 + min <= 1440 ? near((h * 60 + min) / 1440) : null;
  }
  const n = t && Number.isFinite(+t.replace(/%$/, '')) ? +t.replace(/%$/, '') : NaN;
  return Number.isFinite(n) ? near(isShare(by) ? n / 100 : n) : null;
}
export const headText = (v: number, o: Open | null = openNow()) => (o?.input ? inputText(o.input, v) : timeText(v));
export const readHead = (text: string, o: Open | null = openNow()) => (o?.input ? readInput(o.input, text) : readTime(text));
