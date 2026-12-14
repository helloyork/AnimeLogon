// The timeline docked under the stage and the list of layers. Its line of controls is the time of the
// project's stage (stageclock.ts): back to the start, a frame back, play and pause, a frame on, the moment
// shown, which is pressed to type another; whether it plays round the main timeline, how long that is, whether
// edits at the playhead write keys, which tracks show, and the speed it plays at. Under that, the ruler, to
// drag the moment along, with the moment of the still picture and the end of the main timeline on it, each
// dragged to change it; and under the ruler the dope sheet (DopeSheet.tsx): the tracks' names in a column as
// wide as the list of layers above it, their keys beside them, and the playhead running down through them.
// Its top edge is dragged to make it higher or lower; drawn down past its lowest it folds to its line of
// controls, as it does on a double click, with its button there or with the one beside the columns' (columns.tsx), and
// folded the ruler is in that line. How it
// was left is kept (columns.tsx useDock). While a tool that paints or moves points has stopped the clock
// (toolhold.ts), the line says which, beside the moment.
//
// With a clip open (clipview.ts) all of it is that clip's: the ruler goes over its own time, or the input it follows, the
// tracks are those in it, and the names' head says which clip it is and takes back to the main timeline (ClipBar.tsx).
//
// The moment and the playhead follow the clock on every frame of the page without going through React, so
// that playing re-renders nothing. The ruler shows the main timeline, and where the clock plays on past its end
// the stretch of that length it is in; Ctrl with the wheel zooms it, and a double click on it shows the whole again.
import { Menu, MenuDivider, MenuItemCheckbox, MenuItemRadio, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { ArrowRepeatAll16Regular, ChevronDown12Regular, ChevronDown16Regular, ChevronLeft16Regular, ChevronRight16Regular, ChevronUp16Regular, Pause16Regular, Play16Regular, Previous16Regular, Record16Filled } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useMemo, useReducer, useRef, useState, type CSSProperties, type KeyboardEvent as ReactKeyboardEvent, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr, type Key } from '../i18n';
import { motion, pv, subscribePreview } from '../preview';
import { useStore } from '../store';
import type { ProjectScene } from '../types';
import { Button, cx, IconButton, Segmented, Select } from '../ui/controls';
import { DOCK, dockDragged } from './columnwidths';
import type { DockHeld } from './columns';
import { animated, foundRows, rowsOver, rulerView, sheetRows, shownFor, tOf, type Names, type Open, type View } from './sheet';
import { ClipBar, clipColour } from './ClipBar';
import { followScene, headHeld, headNow, headText, headToStart, inputText, leaveClip, looping, openNow, playHead, readHead, seekHead, setLooping, snapHead, stepHead, useClipView } from './clipview';
import { KeyRange } from './KeyRange';
import { DopeSheet, PAD } from './DopeSheet';
import { CurveView } from './CurveView';
import { boneLabel, boneLabelIn, boneNamed, countOf } from './bonetree';
import { holderName, propertyName, trackName } from './keyframes';
import { keepTracks, loopsBroken, setAutoKey, tracksActedOn, useKeying } from './keying';
import { typedInto } from './keyplace';
import { lengthSet, setSmoothLoops, useSmoothLoops } from './loops';
import { CAMERA, chainsOf, chosen, edit, findLayer, SHAPE, shapeOf } from './scene';
import { holdersOf } from './selection';
import { effectLabel } from './scenewords';
import { withKey } from './shortcuts';
import { setSnapping, snapFrame, snapping, useSnapping, type Snapping } from './snapping';
import { frameRate, RATES, readTime, seekStage, setFrameRate, setStageSpeed, SPEEDS, stageFor, stageHeld, stageHeldFor, stageTime, timeText, useStageClock } from './stageclock';
import { timelineKey } from './timelinekeys';
import { foldRows, ROW, useFoldedRows } from './TrackNames';
import './toolhold';

// The least room between two numbers on the ruler, in pixels.
const LABEL_ROOM = 44, LABEL_HALF = 16;
const LABEL_STEPS = [0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600];
// On the ruler of a clip: one of seconds may be a few frames long; a day goes by hours and quarters of them, other inputs
// by parts of their range.
const CLIP_STEPS = [0.01, 0.02, 0.05, ...LABEL_STEPS], DAY_STEPS = [5, 15, 30, 60, 120, 180, 360, 720].map(m => m / 1440), PART_STEPS = [0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1];
const stepsOf = (o: Open | null): number[] => (!o ? LABEL_STEPS : !o.input ? CLIP_STEPS : o.input === 'clock.day' ? DAY_STEPS : PART_STEPS.map(p => p * 10 ** Math.ceil(Math.log10(o.high - o.low))));
// How far a press of an arrow key on the top edge moves it.
const STEP = 16;
// The room shown past the end of the main timeline, as a part of it, to take hold of the end by.
const BEYOND = 0.05;
// The ruler's height: the names' head and the ruler stay at the top while the tracks go under them.
const RULER = 28;
// How near a whole or half second, in pixels, a mark dragged on the ruler lands on it.
const SNAP = 6;

// Whether the stage has a time to show: a project's picture that moves, where things may move.
export function stageTimed() {
  return pv.animated && motion();
}

// Which tracks show: the selected layers', or every one that has keys. Kept while the window lasts.
let showAll = localStorage.getItem('editor.tracks') === 'all';
// Whether the curves show in the dope sheet's place.
let curvesShown = localStorage.getItem('editor.timeline.view') === 'curves';

export function Timeline({ of }: { of: DockHeld }) {
  const s = useStore();
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const project = s.project, scene = project?.scene ?? null, timed = !!scene && stageTimed(), folded = of.dock.folded;
  if (project) stageFor(project.id);
  // Opened again later, the project starts at 0.
  useEffect(() => () => stageFor(''), []);
  // The clip open on it, if one is; another project's main timeline shows first.
  const clipView = useClipView(), open = openNow(scene);
  useEffect(() => () => leaveClip(), [project?.id]);
  const clock = useStageClock(), keys = useKeying();
  // How long what shows is: the main timeline, or the clip open; an input's from its lowest to its highest.
  const main = scene?.length || 12, length = open ? open.high : main, low = open?.low ?? 0, loop = looping();
  useEffect(() => { if (scene) followScene(scene); }, [scene]);
  const [all, setAll] = useState(showAll);
  const [curves, setCurves] = useState(curvesShown);
  const section = useRef<HTMLElement>(null), refocus = useRef(false);
  const showCurves = (on: boolean) => {
    curvesShown = on;
    localStorage.setItem('editor.timeline.view', on ? 'curves' : 'sheet');
    setCurves(on);
  };
  // Ctrl+Tab switches between the dope sheet and the curves: in the timeline, and where nothing has the focus, as after a
  // button of the timeline was clicked, which gives it back.
  const switchView = (e: KeyboardEvent) => {
    if (folded || e.key !== 'Tab' || !e.ctrlKey || e.altKey || e.metaKey) return;
    e.preventDefault();
    refocus.current = !!(e.target as HTMLElement).closest?.('.time-keys');
    showCurves(!curves);
  };
  // Its keys are the same wherever the focus is in it (timelinekeys.ts): not where something is typed or a menu or the
  // clip's properties are open, which take them.
  const keyed = (e: ReactKeyboardEvent<HTMLElement>) => {
    const at = e.target as HTMLElement;
    if (e.defaultPrevented || typedInto(at) || !section.current?.contains(at)) return;
    if (!timelineKey(e, !!at.closest('button, input, [role="combobox"], [role="slider"], [role="separator"]'))) return;
    e.preventDefault();
    e.stopPropagation();
  };
  // A click on what takes no focus, or on a button among the tracks' names, gives it to the keys of the view that shows.
  // The ruler and the line of controls have keys of their own.
  const clicked = (e: ReactMouseEvent<HTMLElement>) => {
    const at = e.target as HTMLElement, button = at.closest('button');
    if (!e.detail || !section.current?.contains(at) || at.closest('.time-line, .edge, input, [aria-haspopup]') || (at.closest('.time-strip') && !at.closest('.key-range'))) return;
    window.setTimeout(() => {
      const has = document.activeElement;
      if (!has || has === document.body || has === button || has === strip.current) section.current?.querySelector<HTMLElement>('.time-keys canvas')?.focus({ preventScroll: true });
    }, 0);
  };
  const switching = useRef(switchView);
  switching.current = switchView;
  useEffect(() => {
    const key = (e: KeyboardEvent) => { if (e.target === document.body) switching.current(e); };
    window.addEventListener('keydown', key);
    return () => window.removeEventListener('keydown', key);
  }, []);
  // Switched by its key, the keys of the view switched to have the focus, as the other's had.
  useEffect(() => {
    if (!refocus.current) return;
    refocus.current = false;
    section.current?.querySelector<HTMLElement>('.time-keys canvas')?.focus();
  }, [curves]);

  const track = useRef<HTMLDivElement>(null), readout = useRef<HTMLButtonElement>(null), strip = useRef<HTMLDivElement>(null);
  const head = useRef<HTMLDivElement>(null), line = useRef<HTMLDivElement>(null), endLine = useRef<HTMLDivElement>(null), past = useRef<HTMLDivElement>(null);
  const stillLine = useRef<HTMLDivElement>(null), stillFlag = useRef<HTMLDivElement>(null), stillAt = useRef<HTMLSpanElement>(null), endGrip = useRef<HTMLDivElement>(null);
  const [width, setWidth] = useState(0);
  // What part of the time shows: the whole of the main timeline, unless zoomed; where the clock plays on past its end,
  // the stretch of that length the moment is in (sheet.ts rulerView). It never grows by itself.
  const [zoom, setZoom] = useState<{ from: number; span: number } | null>(null);
  const [page, setPage] = useState(0);
  const fit = open?.input ? length - low : length * (1 + BEYOND);
  const most = open?.input ? length - low : length * 4;
  // A clip opened shows whole, and its keys have the focus where what opened it is gone and left it nowhere, so that
  // Escape goes back; a menu gives its own back first.
  useEffect(() => {
    setZoom(null);
    if (!clipView.clip) return;
    const timer = setTimeout(() => { if (document.activeElement === document.body) section.current?.querySelector<HTMLElement>('.time-keys canvas')?.focus(); }, 200);
    return () => clearTimeout(timer);
  }, [clipView.clip]);
  const view: View = { from: zoom?.from ?? (open ? low : page), span: Math.min(zoom?.span ?? fit, most), width: Math.max(1, width - 2 * PAD) };
  const viewRef = useRef(view);
  viewRef.current = view;
  // What is being typed in place of the moment, or of the length.
  const [typing, setTyping] = useState<string | null>(null);
  const typingRef = useRef(false);
  const [lengthTyped, setLengthTyped] = useState<string | null>(null);
  const [stillTyped, setStillTyped] = useState<string | null>(null);
  const giveBack = useGiveBack();

  useLayoutEffect(() => {
    const el = track.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setWidth(el.parentElement!.clientWidth));
    ro.observe(el.parentElement!);
    setWidth(el.parentElement!.clientWidth);
    return () => ro.disconnect();
  }, [!!scene, folded]);

  // The moment and the playhead, each frame.
  useEffect(() => {
    if (!timed) return;
    let frame = 0, said = '', saidIn: Element | null = null;
    const follow = () => {
      const t = headNow(), v = viewRef.current;
      const from = open ? low : rulerView(t, length, loop, BEYOND).from;
      setPage(p => (p === from ? p : from));
      const text = headText(t), left = `${((t - v.from) / v.span) * 100}%`, out = t < v.from || t > v.from + v.span;
      if (readout.current && (text !== said || readout.current !== saidIn)) {
        readout.current.textContent = said = text;
        saidIn = readout.current;
      }
      for (const el of [head.current, line.current]) {
        if (!el) continue;
        if (el.style.left !== left) el.style.left = left;
        el.hidden = out;
      }
      if (strip.current && headHeld()) {
        strip.current.setAttribute('aria-valuenow', t.toFixed(2));
        strip.current.setAttribute('aria-valuetext', text);
      }
      frame = requestAnimationFrame(follow);
    };
    follow();
    return () => cancelAnimationFrame(frame);
  }, [timed, loop, length, open]);

  // The rows of the dope sheet.
  const closed = useFoldedRows(), [query, setQuery] = useState<string | null>(null);
  const holders = useMemo(() => (!scene ? [] : open ? animated(scene, open.clip) : all ? animated(scene) : shownFor(scene, holdersOf(s.sel.inst, chosen(), scene))), [scene, all, s.sel, s.also, open?.clip]);
  // Found by what is typed over their names, folded or not.
  const searched = query?.trim() ?? '';
  const rows = useMemo(() => (!scene ? [] : searched ? foundRows(sheetRows(scene, holders, new Set(), namesOf(scene), open?.clip), searched) : sheetRows(scene, holders, closed, namesOf(scene), open?.clip)), [scene, holders, searched, closed, open?.clip]);
  const smooth = useSmoothLoops(), broken = useMemo(() => smooth && !!scene && loopsBroken(tracksActedOn(scene), scene), [smooth, scene, keys.picked, keys.selected]);
  useEffect(() => setQuery(null), [project?.id]);
  // The additive track made last comes into view, under its value: what they are in is unfolded and the rows go there.
  const toShow = useRef('');
  useEffect(() => {
    const key = 't:' + keys.added?.track;
    if (!keys.added || !scene || folded) return;
    const all = sheetRows(scene, holders, new Set(), namesOf(scene), open?.clip), over = rowsOver(all, all.findIndex(r => r.key === key));
    if (!over.length) return;
    toShow.current = key;
    foldRows(over.filter(r => r.kind !== 'track').map(r => r.key), false);
  }, [keys.added]);
  useLayoutEffect(() => {
    const key = toShow.current, at = key ? rows.findIndex(r => r.key === key) : -1, list = section.current?.querySelector('.time-names')?.parentElement;
    toShow.current = '';
    if (at < 0 || !list) return;
    const value = rows.indexOf(rowsOver(rows, at).at(-1)!), room = list.clientHeight - RULER;
    list.scrollTop = Math.min(value * ROW, Math.max(list.scrollTop, (at + 1) * ROW - room));
  });
  // Tracks played alone, picked and taking what is done on the stage are this project's, while it has them.
  useEffect(() => keepTracks(null, true), [project?.id]);
  useEffect(() => keepTracks(scene), [scene]);

  if (!scene) return null;

  // The moment under a point of the ruler, on a frame.
  const timeAt = (clientX: number, exact = false) => {
    const r = track.current!.getBoundingClientRect(), t = tOf(viewRef.current, clientX - r.left);
    return exact ? Math.max(low, t) : snapHead(t);
  };
  // Dragged along the ruler, the stage shows each moment held there; let go, it plays on from the last if it was
  // playing before.
  const onDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0 || !timed) return;
    e.preventDefault();
    const el = e.currentTarget, playing = !headHeld();
    el.focus();
    el.setPointerCapture(e.pointerId);
    seekHead(timeAt(e.clientX));
    const move = (ev: PointerEvent) => seekHead(timeAt(ev.clientX));
    const up = () => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      if (playing) playHead(true);
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  const least = open ? 0.01 : 0.1, setLength = (t: number, spread: boolean) => edit(lengthSet(scene, open?.clip ?? null, t, spread));
  // A mark on the ruler dragged: the still picture's moment, which the stage shows while it is dragged, or the end of
  // the main timeline or of the clip open, which spreads the keys on it over its new length unless Alt is held as it is
  // let go.
  const dragMark = (what: 'still' | 'end') => (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0) return;
    e.preventDefault();
    e.stopPropagation();
    const el = e.currentTarget, was = stageTime(), playing = !stageHeld();
    el.setPointerCapture(e.pointerId);
    // Moved as far as the pointer goes from where it took hold, wherever on the mark that was.
    const from = what === 'still' ? scene.still : length, grasped = timeAt(e.clientX, true) - from, x0 = e.clientX;
    let at = from, moved = false;
    const place = (t: number) => {
      const left = `${((t - viewRef.current.from) / viewRef.current.span) * 100}%`;
      for (const m of what === 'still' ? [stillLine.current, stillFlag.current] : [endLine.current, endGrip.current]) if (m) m.style.left = left;
      if (what === 'end' && past.current) past.current.style.left = left;
    };
    const move = (ev: PointerEvent) => {
      if (!moved && Math.abs(ev.clientX - x0) < 3) return;
      moved = true;
      // On a whole or half second that the pointer, or the mark, is near: the one under the pointer, wherever the mark
      // was taken hold of; else on a frame. Anywhere with Ctrl.
      const pointed = timeAt(ev.clientX, true), t = pointed - grasped, perSecond = viewRef.current.width / viewRef.current.span;
      const half = (v: number) => Math.round(v * 2) / 2, by = (v: number) => Math.abs(v - half(v)) * perSecond <= SNAP;
      const near = ev.ctrlKey || !snapping().on ? t : by(pointed) ? half(pointed) : by(t) ? half(t) : snapFrame(t, false);
      at = what === 'still' ? Math.max(0, Math.min(length, near)) : Math.max(least, Math.min(3600, near));
      place(at);
      if (what === 'still') {
        seekStage(at);
        if (stillAt.current) {
          stillAt.current.hidden = false;
          stillAt.current.textContent = timeText(at);
        }
      }
    };
    const up = (ev: PointerEvent) => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      const done = ev.type === 'pointerup';
      if (stillAt.current) stillAt.current.hidden = true;
      if (what === 'still' && done && !moved) {
        // Clicked, its moment is typed.
        setStillTyped(timeText(scene.still));
        seekStage(was, playing);
      } else if (what === 'still') {
        if (done && Math.abs(at - scene.still) > 1e-6) void edit([{ do: 'sceneStill', still: +at.toFixed(4) }]);
        else { place(scene.still); seekStage(was, playing); }
      } else if (done && Math.abs(at - length) > 1e-6) void setLength(+at.toFixed(4), !ev.altKey).then(a => { if (!a.ok) place(length); });
      else place(length);
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  // A moment typed is held there as it is, between frames too; what is not one leaves the clock as it was.
  const typed = (keep: boolean) => {
    if (!typingRef.current) return;
    typingRef.current = false;
    const t = keep && typing !== null ? readHead(typing) : null;
    setTyping(null);
    if (t !== null) seekHead(t);
  };
  // The still picture's moment typed, within the main timeline; what is not a moment leaves it as it was.
  const stillDone = (keep: boolean) => {
    const t = keep && stillTyped !== null ? readTime(stillTyped) : null;
    setStillTyped(null);
    if (t !== null && Math.abs(Math.min(length, t) - scene.still) > 1e-6) void edit([{ do: 'sceneStill', still: +Math.min(length, t).toFixed(4) }]);
  };
  // A length typed: the keys spread over it, or with Alt as Enter is pressed, kept where they are.
  const lengthDone = (keep: boolean, spread = true) => {
    const t = keep && lengthTyped !== null ? readTime(lengthTyped) : null;
    setLengthTyped(null);
    if (t !== null && t >= least && Math.abs(t - length) > 1e-6) void setLength(+t.toFixed(4), spread);
  };
  // On one of the line's lists while it is shut, Home, comma and period are the stage's time as they are elsewhere
  // (keys.ts), rather than a search among its entries that opens it.
  const timeOnList = (e: ReactKeyboardEvent<HTMLElement>) => {
    const el = e.target as HTMLElement;
    if (!timed || e.altKey || e.ctrlKey || e.metaKey || !el.closest('.select') || el.getAttribute('aria-expanded') === 'true') return;
    if (e.key === 'Home') headToStart();
    else if (e.key === ',' || e.key === '.') stepHead(e.key === ',' ? -1 : 1);
    else return;
    e.preventDefault();
    e.stopPropagation();
  };
  const onKey = (e: ReactKeyboardEvent<HTMLDivElement>) => {
    if (e.altKey || e.ctrlKey || e.metaKey || !timed) return;
    // A second, an hour, a tenth of an input.
    const more = !open?.input ? frameRate() : open.input === 'clock.day' ? 12 : 10, second = e.shiftKey ? more : 1;
    switch (e.key) {
      case 'ArrowLeft': case 'ArrowDown': stepHead(-second); break;
      case 'ArrowRight': case 'ArrowUp': stepHead(second); break;
      case 'PageDown': stepHead(-more); break;
      case 'PageUp': stepHead(more); break;
      case 'Home': headToStart(); break;
      case 'End': seekHead(length); break;
      default: return;
    }
    e.preventDefault();
  };

  // A number every so many seconds, as many as there is room for, and ticks between them.
  const perSecond = view.width / view.span, steps = stepsOf(open), every = steps.find(n => n * perSecond >= LABEL_ROOM) ?? steps.at(-1)!;
  const tick = steps.slice().reverse().find(n => n < every && Math.abs(every / n - Math.round(every / n)) < 1e-6 && n * perSecond >= 8) ?? every;
  const ticks: { at: number; major: boolean }[] = [];
  for (let n = Math.ceil(view.from / tick - 1e-9); width > 0 && n * tick <= view.from + view.span + 1e-9 && ticks.length < 1000; n++) {
    const at = +(n * tick).toFixed(open?.input ? 8 : 4);
    if (open?.input && at > open.high + 1e-9) break;
    ticks.push({ at, major: Math.abs(at / every - Math.round(at / every)) < 1e-6 });
  }
  const pct = (t: number) => `${((t - view.from) / view.span) * 100}%`;
  const label = (t: number) => (open?.input ? inputText(open.input, t) : every < 1 ? `${+t.toFixed(every < 0.1 ? 2 : 1)}s` : `${Math.round(t)}s`);
  // A number under the handle of the end stands beside it, on the side it is on.
  const covered = (t: number) => {
    const past = (t - length) * perSecond;
    return !folded && !open?.input && Math.abs(past) < LABEL_HALF && (past > 0.5 ? 'after-end' : 'before-end');
  };
  const playing = !headHeld(), title = tr('timeline.title'), heldFor = timed ? stageHeldFor() : '';
  const ruler = (
    <div ref={strip} className="time-strip" role="slider" tabIndex={timed ? 0 : -1} aria-label={tr('canvas.time')} aria-valuemin={low} aria-valuemax={length}
      aria-disabled={!timed || undefined} onPointerDown={onDown} onKeyDown={onKey} onDoubleClick={() => setZoom(null)}>
      <div ref={track} className="time-track">
        {ticks.map(k => (
          <span key={k.at} className={k.major ? 'tick major' : 'tick'} style={{ left: pct(k.at) }}>
            {k.major && <i className={cx('num', open?.input && k.at > open.high - 1e-9 && 'at-end', covered(k.at))}>{label(k.at)}</i>}
          </span>
        ))}
        {!folded && !open?.input && (
          <>
            {open ? null : stillTyped === null ? (
              <div ref={stillFlag} className="time-still-flag" style={{ left: pct(scene.still) }} title={tr('timeline.still.tip', { at: timeText(scene.still) })}
                onPointerDown={dragMark('still')}>{tr('timeline.still')}<span ref={stillAt} className="time-still-at num" hidden /></div>
            ) : (
              <input className="time-still-input num" style={{ left: pct(scene.still) }} autoFocus aria-label={tr('timeline.still')} value={stillTyped}
                onChange={e => setStillTyped(e.target.value)} onFocus={e => e.target.select()} onBlur={() => stillDone(true)} onPointerDown={e => e.stopPropagation()}
                onKeyDown={e => {
                  // Its keys are its own, not the ruler's.
                  e.stopPropagation();
                  if (e.key === 'Enter') stillDone(true);
                  else if (e.key === 'Escape') stillDone(false);
                  else return;
                  e.preventDefault();
                }} />
            )}
            <div ref={endGrip} className="time-end-grip" style={{ left: pct(length) }} title={tr(open ? 'clip.end.tip' : 'timeline.end.tip')} aria-label={tr(open ? 'clip.length' : 'timeline.length')} onPointerDown={dragMark('end')} />
          </>
        )}
        {!folded && <KeyRange s={scene} view={view} refs={() => rows.flatMap(r => (r.kind === 'track' || !r.open ? r.of : []))} />}
        {timed && <div ref={head} className={cx('time-head', !folded && 'short')} />}
      </div>
    </div>
  );
  return (
    <section ref={section} className={cx('timeline', folded && 'folded', !timed && 'still', open && 'in-clip')} aria-label={title} style={open ? { '--clip': clipColour(scene, open.clip) } as CSSProperties : undefined}
      onKeyDown={e => { switchView(e.nativeEvent); keyed(e); }} onClickCapture={clicked}>
      {!folded && <DockEdge of={of} />}
      <div className="time-line" data-own-keys onPointerDownCapture={giveBack.pressed} onClickCapture={giveBack.clicked}
        onKeyDownCapture={e => { giveBack.keyed(e); timeOnList(e); }}>
        <IconButton size="sm" label={tr('canvas.time.start')} tip={tr('canvas.time.start.tip')} icon={<Previous16Regular />} disabled={!timed} onClick={headToStart} />
        <IconButton size="sm" className="time-step" label={tr('canvas.time.back')} tip={tr('canvas.time.back.tip')} icon={<ChevronLeft16Regular />} disabled={!timed} onClick={() => stepHead(-1)} />
        <IconButton size="sm" label={tr(playing && timed ? 'canvas.pause' : 'canvas.play')} tip={withKey(tr(playing && timed ? 'canvas.pause' : 'canvas.play'), 'play')} icon={playing && timed ? <Pause16Regular /> : <Play16Regular />} disabled={!timed}
          onClick={() => playHead(!playing)} />
        <IconButton size="sm" className="time-step" label={tr('canvas.time.forward')} tip={tr('canvas.time.forward.tip')} icon={<ChevronRight16Regular />} disabled={!timed} onClick={() => stepHead(1)} />
        {typing === null ? (
          <button ref={readout} type="button" className="time-now num" title={tr('canvas.time.type')} disabled={!timed}
            onClick={() => { typingRef.current = true; setTyping(headText(headNow())); }}>{timed ? undefined : headText(low)}</button>
        ) : (
          <input className="time-now num" autoFocus aria-label={tr('canvas.time')} value={typing} onChange={e => setTyping(e.target.value)}
            onFocus={e => e.target.select()} onBlur={() => typed(true)}
            onKeyDown={e => {
              if (e.key === 'Enter') typed(true);
              else if (e.key === 'Escape') typed(false);
              else return;
              e.preventDefault();
              e.stopPropagation();
            }} />
        )}
        <span className="time-total num" aria-hidden="true">/ {headText(length)}</span>
        {heldFor && <span className="time-held" role="status"><Pause16Regular />{tr('timeline.held', { tool: tr(heldFor as Key) })}</span>}
        <IconButton size="sm" className="time-loop" aria-pressed={loop} label={tr('timeline.loop')} icon={<ArrowRepeatAll16Regular />}
          onClick={() => setLooping(!loop)} />
        <IconButton size="sm" className="time-loop" aria-pressed={broken ? 'mixed' : smooth} label={tr('timeline.smooth')} tip={tr(broken ? 'timeline.smooth.broken' : 'timeline.smooth.tip')} icon={<SmoothLoop />} onClick={() => setSmoothLoops(!smooth)} />
        {open?.input ? null : lengthTyped === null ? (
          <Button size="sm" className="time-length" tip={tr(open ? 'clip.length.tip' : 'timeline.length.tip')} onClick={() => setLengthTyped(String(+length.toFixed(3)))}>
            {tr('timeline.length.is', { n: +length.toFixed(2) })}
          </Button>
        ) : (
          <input className="time-length num" autoFocus aria-label={tr(open ? 'clip.length' : 'timeline.length')} value={lengthTyped} onChange={e => setLengthTyped(e.target.value)}
            onFocus={e => e.target.select()} onBlur={() => lengthDone(true)}
            onKeyDown={e => {
              if (e.key === 'Enter') lengthDone(true, !e.altKey);
              else if (e.key === 'Escape') lengthDone(false);
              else return;
              e.preventDefault();
              e.stopPropagation();
            }} />
        )}
        <Button size="sm" className={cx('time-auto', keys.auto && 'on')} aria-pressed={keys.auto} icon={<Record16Filled />} tip={tr('timeline.auto.tip')}
          aria-label={tr('timeline.auto')} onClick={() => setAutoKey(!keys.auto)}><span className="said">{tr('timeline.auto')}</span></Button>
        {!folded && <SnapMenu />}
        {folded ? ruler : <span className="grow" />}
        {!folded && (
          <div className="time-views" title={withKey(tr('timeline.view.tip'), 'timeline.view')}>
            <Segmented label={tr('timeline.view')} value={curves ? 'curves' : 'sheet'} onChange={v => showCurves(v === 'curves')}
              options={[{ value: 'sheet', label: tr('timeline.view.sheet') }, { value: 'curves', label: tr('timeline.view.curves') }]} />
          </div>
        )}
        {!folded && !open && (
          <Select size="sm" className="time-shows" label={tr('timeline.shows')} value={all ? 'all' : 'selected'}
            onChange={v => { showAll = v === 'all'; localStorage.setItem('editor.tracks', showAll ? 'all' : 'selected'); setAll(showAll); giveBack.chosen(); }}
            options={[{ value: 'selected', label: tr('timeline.shows.selected') }, { value: 'all', label: tr('timeline.shows.all') }]} />
        )}
        <Select size="sm" className="time-speed" label={tr('canvas.time.speed')} value={String(clock.speed)} disabled={!timed} onChange={v => { setStageSpeed(Number(v)); giveBack.chosen(); }}
          options={SPEEDS.map(n => ({ value: String(n), label: `${n}×` }))} />
        <IconButton size="sm" className="time-fold" aria-expanded={!folded} label={title} tip={withKey(tr(folded ? 'columns.show' : 'columns.hide', { name: title }), 'panel.bottom')}
          icon={folded ? <ChevronUp16Regular /> : <ChevronDown16Regular />} onClick={() => of.fold(!folded)} />
      </div>
      {!folded && (
        <div className="time-body">
          <ClipBar s={scene} open={open} query={query} onQuery={setQuery} folded={holders.length > 0 && holders.every(h => closed.has('h:' + h))} onFold={on => foldRows(holders.map(h => 'h:' + h), on)} />
          <div className="time-ruler" data-own-keys>{ruler}</div>
          {(() => {
            const onView = (v: View) => setZoom(Math.abs(v.from - (open ? low : page)) < 1e-9 && Math.abs(v.span - fit) < 1e-9 ? null : { from: v.from, span: v.span });
            // Down through the tracks: past the end of the main timeline, its end, the still picture's moment and the playhead.
            const lane = (
              <div className="time-lane" aria-hidden="true">
                {!open?.input && <div ref={past} className="time-past" style={{ left: pct(length) }} />}
                {!open?.input && <div ref={endLine} className="time-end" style={{ left: pct(length) }} />}
                {!open && <div ref={stillLine} className="time-still" style={{ left: pct(scene.still) }} />}
                {timed && <div ref={line} className="time-head" />}
              </div>
            );
            return curves
              ? <CurveView rows={rows} view={view} s={scene} open={open} most={most} top={RULER} pad={PAD} onView={onView}>{lane}</CurveView>
              : <DopeSheet rows={rows} view={view} s={scene} open={open} most={most} top={RULER} onView={onView}>{lane}</DopeSheet>;
          })()}
        </div>
      )}
    </section>
  );
}

// What keys dragged land on, and how many frames a second the timeline goes by: turned off and on with the one button,
// chosen with the other.
function SnapMenu() {
  const snap = useSnapping(), rate = frameRate(), kinds: [keyof Snapping, Key][] = [['frames', 'timeline.snap.frames'], ['head', 'timeline.snap.head'], ['keys', 'timeline.snap.keys']];
  return (
    <span className="time-snap">
      <IconButton size="sm" className="time-loop" aria-pressed={snap.on} label={tr('timeline.snap')} tip={tr('timeline.snap.tip')} icon={<Magnet />} onClick={() => setSnapping({ on: !snapping().on })} />
      <Menu positioning={{ position: 'above', align: 'start', offset: 4 }} checkedValues={{ on: kinds.filter(([k]) => snap[k]).map(([k]) => k), rate: [String(rate)] }}
        onCheckedValueChange={(_, d) => {
          if (d.name === 'rate') { if (d.checkedItems[0]) setFrameRate(+d.checkedItems[0]); }
          else setSnapping(Object.fromEntries(kinds.map(([k]) => [k, d.checkedItems.includes(k)])));
        }}>
        <MenuTrigger disableButtonEnhancement>
          <IconButton size="sm" className="time-more" label={tr('timeline.snap.options')} icon={<ChevronDown12Regular />} />
        </MenuTrigger>
        <MenuPopover className="menu">
          <MenuList>
            {kinds.map(([k, label]) => <MenuItemCheckbox key={k} name="on" value={k}>{tr(label)}</MenuItemCheckbox>)}
            <MenuDivider />
            {RATES.map(n => <MenuItemRadio key={n} name="rate" value={String(n)}>{tr('timeline.rate', { n })}</MenuItemRadio>)}
          </MenuList>
        </MenuPopover>
      </Menu>
    </span>
  );
}
// Two marks the icons have none of: a magnet, and a curve that comes round to where it began.
const Magnet = () => (
  <svg width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.1" strokeLinejoin="round" aria-hidden="true">
    <path d="M2.5 2.5h3v5.2a2.5 2.5 0 0 0 5 0V2.5h3v5.2a5.5 5.5 0 0 1-11 0zM2.5 5.2h3M10.5 5.2h3" />
  </svg>
);
const SmoothLoop = () => (
  <svg width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.1" strokeLinecap="round" aria-hidden="true">
    <path d="M2.2 8c1.4-6.2 3.6-6.2 5.8 0s4.4 6.2 5.8 0" />
    <circle cx="2.2" cy="8" r="1.3" fill="currentColor" stroke="none" /><circle cx="13.8" cy="8" r="1.3" fill="currentColor" stroke="none" />
  </svg>
);

// What the rows of the dope sheet are called: layers and the camera, properties as the panel labels them, effects
// as the layer's list names them, bones by their own names or their chain and their place in it.
function namesOf(s: ProjectScene): Names {
  return {
    holder: id => holderName(id === CAMERA ? '' : id, s),
    track: (id, track) => trackName(id, track, s),
    physics: () => tr('bones.physics'),
    property: (id, property) => propertyName(id === CAMERA ? '' : id, property, s),
    effect: (layer, effect) => {
      const l = findLayer(layer, s)?.layer, e = l?.effects.find(x => x.id === effect);
      return l && e ? effectLabel(l, e) : effect;
    },
    bone: (layer, bone) => {
      const l = findLayer(layer, s)?.layer, chains = chainsOf(l, s);
      // A shape of the layer's rig goes by its name.
      if (bone.startsWith(SHAPE)) return shapeOf(l, bone.slice(SHAPE.length), s)?.name ?? bone;
      const chain = chains.find(x => x.id === bone), at = boneNamed(chains, bone);
      return chain ? (countOf(chain) === 1 ? boneLabel(chain, 0) : chain.name) : at ? boneLabelIn(chains, at) : bone;
    },
  };
}

// A list of the line's opened with the pointer gives up the focus once something is chosen in it, back to the page as
// after a click on the stage, so that the keys of the stage and of the timeline go on as they did; opened from the
// keyboard, it keeps it. So does a button of the line clicked with the pointer (play, loop, auto key): the arrow keys
// go on moving what is selected on the stage.
function useGiveBack() {
  // Whether the list was opened with the pointer.
  const pressed = useRef(false);
  return useMemo(() => ({
    pressed(e: ReactPointerEvent<HTMLElement>) {
      if ((e.target as HTMLElement).closest('.select')) pressed.current = true;
    },
    keyed(e: ReactKeyboardEvent<HTMLElement>) {
      if ((e.target as HTMLElement).closest('.select')) pressed.current = false;
    },
    clicked(e: ReactMouseEvent<HTMLElement>) {
      // A click the keyboard made has no count.
      const button = (e.target as HTMLElement).closest('button');
      if (!e.detail || !button || button.closest('.select')) return;
      // Unless what it opened has taken the focus meanwhile (the moment or the length, typed).
      window.setTimeout(() => { if (document.activeElement === button) button.blur(); }, 0);
    },
    chosen() {
      if (!pressed.current) return;
      pressed.current = false;
      // After the list has closed and put the focus on its button.
      window.setTimeout(() => { if (document.activeElement instanceof HTMLElement) document.activeElement.blur(); }, 0);
    },
  }), []);
}

// The timeline's top edge.
function DockEdge({ of }: { of: DockHeld }) {
  const { dock, set, keep, fold } = of;
  const [held, setHeld] = useState(false);
  const height = (el: HTMLElement) => Math.round(el.closest('.timeline')!.getBoundingClientRect().height);
  const down = (e: ReactPointerEvent<HTMLElement>) => {
    if (e.button !== 0) return;
    e.preventDefault();
    e.currentTarget.focus();
    const el = e.currentTarget, y0 = e.clientY, from = height(el);
    let next = dock;
    el.setPointerCapture(e.pointerId);
    setHeld(true);
    const move = (ev: PointerEvent) => {
      if (ev.clientY === y0 && next === dock) return;
      next = dockDragged(from - (ev.clientY - y0), dock.height);
      // Folded only once let go: until then it can be drawn up again.
      set({ folded: false, height: next.folded ? DOCK.min : next.height });
    };
    const up = (ev: PointerEvent) => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      setHeld(false);
      if (ev.type === 'pointercancel') set(dock);
      else if (next !== dock) keep(next);
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  const key = (e: ReactKeyboardEvent<HTMLElement>) => {
    const step = e.key === 'ArrowUp' ? 1 : e.key === 'ArrowDown' ? -1 : 0;
    if (e.key === 'Enter') fold(true);
    else if (step && !e.altKey) keep({ folded: false, height: Math.min(DOCK.max, Math.max(DOCK.min, height(e.currentTarget) + step * STEP)) });
    else return;
    e.preventDefault();
  };
  return (
    <div className={cx('edge', 'time', held && 'held')} role="separator" tabIndex={0} aria-orientation="horizontal" aria-label={tr('timeline.edge')}
      aria-valuemin={DOCK.min} aria-valuemax={DOCK.max} aria-valuenow={dock.height || undefined} title={tr('timeline.edge.tip')}
      data-own-keys onPointerDown={down} onDoubleClick={() => fold(true)} onKeyDown={key} />
  );
}
