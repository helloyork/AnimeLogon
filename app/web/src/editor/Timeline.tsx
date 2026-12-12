// The timeline docked under the stage and the list of layers. Its line of controls is the time of the
// project's stage (stageclock.ts): back to the start, a frame back, play and pause, a frame on, the moment
// shown, which is pressed to type another; whether it plays round the main timeline, how long that is, whether
// edits at the playhead write keys, which tracks show, and the speed it plays at. Under that, the ruler, to
// drag the moment along, with the moment of the still picture and the end of the main timeline on it, each
// dragged to change it; and under the ruler the dope sheet (DopeSheet.tsx): the tracks' names in a column as
// wide as the list of layers above it, their keys beside them, and the playhead running down through them.
// Its top edge is dragged to make it higher or lower; drawn down past its lowest it folds to its line of
// controls, as it does on a double click and with its button, and folded the ruler is in that line. How it
// was left is kept (columns.tsx useDock). While a tool that paints or moves points has stopped the clock
// (toolhold.ts), the line says which, beside the moment.
//
// The moment and the playhead follow the clock on every frame of the page without going through React, so
// that playing re-renders nothing. The ruler shows the main timeline, and where the clock plays on past its end
// the stretch of that length it is in; Ctrl with the wheel zooms it, and a double click on it shows the whole again.
import { ArrowRepeatAll16Regular, ChevronDown16Regular, ChevronLeft16Regular, ChevronRight16Regular, ChevronUp16Regular, Pause16Regular, Play16Regular, Previous16Regular, Record16Filled } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useMemo, useReducer, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr, type Key } from '../i18n';
import { motion, pv, subscribePreview } from '../preview';
import { useStore } from '../store';
import type { ProjectScene } from '../types';
import { Button, cx, IconButton, Select } from '../ui/controls';
import { DOCK, dockDragged } from './columnwidths';
import type { DockHeld } from './columns';
import { animated, rulerView, sheetRows, shownFor, tOf, type Names, type View } from './sheet';
import { DopeSheet, PAD, useFoldedRows } from './DopeSheet';
import { CurveView } from './CurveView';
import { boneLabel, boneLabelIn, boneNamed, countOf } from './bonetree';
import { holderName, propertyName, setSceneLength } from './keyframes';
import { setAutoKey, useKeying } from './keying';
import { CAMERA, chainsOf, chosen, edit, findLayer, SHAPE, shapeOf } from './scene';
import { holdersOf } from './selection';
import { effectLabel } from './scenewords';
import { FRAMES, loopStage, onFrame, playStage, readTime, seekStage, setStageSpeed, SPEEDS, stageFor, stageHeld, stageHeldFor, stageTime, stageToStart, stepStage, timeText, useStageClock } from './stageclock';
import './toolhold';

// The least room between two numbers on the ruler, in pixels.
const LABEL_ROOM = 44;
const LABEL_STEPS = [0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600];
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

// Which tracks show: the selected layers', or every one that has keys. Kept while the window lasts, as is whether the
// clock plays round.
let showAll = localStorage.getItem('editor.tracks') === 'all';
// Whether the curves show in the dope sheet's place.
let curvesShown = localStorage.getItem('editor.timeline.view') === 'curves';
let looping = localStorage.getItem('editor.loop') !== 'off';

export function Timeline({ of }: { of: DockHeld }) {
  const s = useStore();
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const project = s.project, scene = project?.scene ?? null, timed = !!scene && stageTimed(), folded = of.dock.folded;
  if (project) stageFor(project.id);
  // Opened again later, the project starts at 0.
  useEffect(() => () => stageFor(''), []);
  const clock = useStageClock(), keys = useKeying();
  const length = scene?.length || 12;
  const [loop, setLoop] = useState(looping);
  useEffect(() => { loopStage(loop ? length : 0); }, [loop, length]);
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
  const fit = length * (1 + BEYOND);
  const most = length * 4;
  const view: View = { from: zoom?.from ?? page, span: Math.min(zoom?.span ?? fit, most), width: Math.max(1, width - 2 * PAD) };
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
      const t = stageTime(), v = viewRef.current;
      const from = rulerView(t, length, loop, BEYOND).from;
      setPage(p => (p === from ? p : from));
      const text = timeText(t), left = `${((t - v.from) / v.span) * 100}%`, out = t < v.from || t > v.from + v.span;
      if (readout.current && (text !== said || readout.current !== saidIn)) {
        readout.current.textContent = said = text;
        saidIn = readout.current;
      }
      for (const el of [head.current, line.current]) {
        if (!el) continue;
        if (el.style.left !== left) el.style.left = left;
        el.hidden = out;
      }
      if (strip.current && stageHeld()) {
        strip.current.setAttribute('aria-valuenow', t.toFixed(2));
        strip.current.setAttribute('aria-valuetext', text);
      }
      frame = requestAnimationFrame(follow);
    };
    follow();
    return () => cancelAnimationFrame(frame);
  }, [timed, loop, length]);

  // The rows of the dope sheet.
  const closed = useFoldedRows();
  const holders = useMemo(() => (!scene ? [] : all ? animated(scene) : shownFor(scene, holdersOf(s.sel.inst, chosen(), scene))), [scene, all, s.sel, s.also]);
  const rows = useMemo(() => (scene ? sheetRows(scene, holders, closed, namesOf(scene)) : []), [scene, holders, closed, closed.size]);

  if (!scene) return null;

  // The moment under a point of the ruler, on a frame.
  const timeAt = (clientX: number, exact = false) => {
    const r = track.current!.getBoundingClientRect(), t = tOf(viewRef.current, clientX - r.left);
    return exact ? Math.max(0, t) : onFrame(t);
  };
  // Dragged along the ruler, the stage shows each moment held there; let go, it plays on from the last if it was
  // playing before.
  const onDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0 || !timed) return;
    e.preventDefault();
    const el = e.currentTarget, playing = !stageHeld();
    el.focus();
    el.setPointerCapture(e.pointerId);
    seekStage(timeAt(e.clientX));
    const move = (ev: PointerEvent) => seekStage(timeAt(ev.clientX));
    const up = () => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      if (playing) playStage(true);
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  // A mark on the ruler dragged: the still picture's moment, which the stage shows while it is dragged, or the end of
  // the main timeline, which spreads the keys on it over its new length unless Alt is held as it is let go.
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
      const near = ev.ctrlKey ? t : by(pointed) ? half(pointed) : by(t) ? half(t) : onFrame(t);
      at = what === 'still' ? Math.max(0, Math.min(length, near)) : Math.max(0.1, Math.min(3600, near));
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
      } else if (done && Math.abs(at - length) > 1e-6) void setSceneLength(+at.toFixed(4), !ev.altKey).then(a => { if (!a.ok) place(length); });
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
    const t = keep && typing !== null ? readTime(typing) : null;
    setTyping(null);
    if (t !== null) seekStage(t);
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
    if (t !== null && t >= 0.1 && Math.abs(t - length) > 1e-6) void setSceneLength(+t.toFixed(4), spread);
  };
  // On one of the line's lists while it is shut, Home, comma and period are the stage's time as they are elsewhere
  // (keys.ts), rather than a search among its entries that opens it.
  const timeOnList = (e: ReactKeyboardEvent<HTMLElement>) => {
    const el = e.target as HTMLElement;
    if (!timed || e.altKey || e.ctrlKey || e.metaKey || !el.closest('.select') || el.getAttribute('aria-expanded') === 'true') return;
    if (e.key === 'Home') stageToStart();
    else if (e.key === ',' || e.key === '.') stepStage(e.key === ',' ? -1 : 1);
    else return;
    e.preventDefault();
    e.stopPropagation();
  };
  const onKey = (e: ReactKeyboardEvent<HTMLDivElement>) => {
    if (e.altKey || e.ctrlKey || e.metaKey || !timed) return;
    const second = e.shiftKey ? FRAMES : 1;
    switch (e.key) {
      case 'ArrowLeft': case 'ArrowDown': stepStage(-second); break;
      case 'ArrowRight': case 'ArrowUp': stepStage(second); break;
      case 'PageDown': stepStage(-FRAMES); break;
      case 'PageUp': stepStage(FRAMES); break;
      case 'Home': stageToStart(); break;
      case 'End': seekStage(length); break;
      default: return;
    }
    e.preventDefault();
  };

  // A number every so many seconds, as many as there is room for, and ticks between them.
  const perSecond = view.width / view.span, every = LABEL_STEPS.find(n => n * perSecond >= LABEL_ROOM) ?? LABEL_STEPS.at(-1)!;
  const tick = LABEL_STEPS.slice().reverse().find(n => n < every && every / n === Math.round(every / n) && n * perSecond >= 8) ?? every;
  const ticks: { at: number; major: boolean }[] = [];
  for (let n = Math.ceil(view.from / tick - 1e-9); width > 0 && n * tick <= view.from + view.span + 1e-9 && ticks.length < 1000; n++) {
    const at = +(n * tick).toFixed(4);
    ticks.push({ at, major: Math.abs(at / every - Math.round(at / every)) < 1e-6 });
  }
  const pct = (t: number) => `${((t - view.from) / view.span) * 100}%`;
  const label = (t: number) => (every < 1 ? `${+t.toFixed(1)}s` : `${Math.round(t)}s`);
  const playing = clock.playing, title = tr('timeline.title'), heldFor = timed ? stageHeldFor() : '';
  const ruler = (
    <div ref={strip} className="time-strip" role="slider" tabIndex={timed ? 0 : -1} aria-label={tr('canvas.time')} aria-valuemin={0} aria-valuemax={length}
      aria-disabled={!timed || undefined} onPointerDown={onDown} onKeyDown={onKey} onDoubleClick={() => setZoom(null)}>
      <div ref={track} className="time-track">
        {ticks.map(k => (
          <span key={k.at} className={k.major ? 'tick major' : 'tick'} style={{ left: pct(k.at) }}>
            {k.major && <i className="num">{label(k.at)}</i>}
          </span>
        ))}
        {!folded && (
          <>
            {stillTyped === null ? (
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
            <div ref={endGrip} className="time-end-grip" style={{ left: pct(length) }} title={tr('timeline.end.tip')} aria-label={tr('timeline.length')} onPointerDown={dragMark('end')} />
          </>
        )}
        {timed && <div ref={head} className={cx('time-head', !folded && 'short')} />}
      </div>
    </div>
  );
  return (
    <section ref={section} className={cx('timeline', folded && 'folded', !timed && 'still')} aria-label={title}
      onKeyDown={e => switchView(e.nativeEvent)}>
      {!folded && <DockEdge of={of} />}
      <div className="time-line" data-own-keys onPointerDownCapture={giveBack.pressed} onClickCapture={giveBack.clicked}
        onKeyDownCapture={e => { giveBack.keyed(e); timeOnList(e); }}>
        <IconButton size="sm" label={tr('canvas.time.start')} tip={tr('canvas.time.start.tip')} icon={<Previous16Regular />} disabled={!timed} onClick={stageToStart} />
        <IconButton size="sm" label={tr('canvas.time.back')} tip={tr('canvas.time.back.tip')} icon={<ChevronLeft16Regular />} disabled={!timed} onClick={() => stepStage(-1)} />
        <IconButton size="sm" label={tr(playing && timed ? 'canvas.pause' : 'canvas.play')} icon={playing && timed ? <Pause16Regular /> : <Play16Regular />} disabled={!timed}
          onClick={() => playStage(!playing)} />
        <IconButton size="sm" label={tr('canvas.time.forward')} tip={tr('canvas.time.forward.tip')} icon={<ChevronRight16Regular />} disabled={!timed} onClick={() => stepStage(1)} />
        {typing === null ? (
          <button ref={readout} type="button" className="time-now num" title={tr('canvas.time.type')} disabled={!timed}
            onClick={() => { typingRef.current = true; setTyping(timeText(stageTime())); }}>{timed ? undefined : timeText(0)}</button>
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
        <span className="time-total num" aria-hidden="true">/ {timeText(length)}</span>
        {heldFor && <span className="time-held" role="status"><Pause16Regular />{tr('timeline.held', { tool: tr(heldFor as Key) })}</span>}
        <IconButton size="sm" className="time-loop" aria-pressed={loop} label={tr('timeline.loop')} icon={<ArrowRepeatAll16Regular />}
          onClick={() => { looping = !loop; localStorage.setItem('editor.loop', looping ? 'on' : 'off'); setLoop(looping); }} />
        {lengthTyped === null ? (
          <Button size="sm" className="time-length" title={tr('timeline.length.tip')} onClick={() => setLengthTyped(String(+length.toFixed(3)))}>
            {tr('timeline.length.is', { n: +length.toFixed(2) })}
          </Button>
        ) : (
          <input className="time-length num" autoFocus aria-label={tr('timeline.length')} value={lengthTyped} onChange={e => setLengthTyped(e.target.value)}
            onFocus={e => e.target.select()} onBlur={() => lengthDone(true)}
            onKeyDown={e => {
              if (e.key === 'Enter') lengthDone(true, !e.altKey);
              else if (e.key === 'Escape') lengthDone(false);
              else return;
              e.preventDefault();
              e.stopPropagation();
            }} />
        )}
        <Button size="sm" className={cx('time-auto', keys.auto && 'on')} aria-pressed={keys.auto} icon={<Record16Filled />} title={tr('timeline.auto.tip')}
          onClick={() => setAutoKey(!keys.auto)}>{tr('timeline.auto')}</Button>
        {folded ? ruler : <span className="grow" />}
        {!folded && (
          <div className="time-views" role="group" aria-label={tr('timeline.view')}>
            <Button size="sm" className={cx(!curves && 'on')} aria-pressed={!curves} title={tr('timeline.view.tip')} onClick={() => showCurves(false)}>{tr('timeline.view.sheet')}</Button>
            <Button size="sm" className={cx(curves && 'on')} aria-pressed={curves} title={tr('timeline.view.tip')} onClick={() => showCurves(true)}>{tr('timeline.view.curves')}</Button>
          </div>
        )}
        {!folded && (
          <Select size="sm" className="time-shows" label={tr('timeline.shows')} value={all ? 'all' : 'selected'}
            onChange={v => { showAll = v === 'all'; localStorage.setItem('editor.tracks', showAll ? 'all' : 'selected'); setAll(showAll); giveBack.chosen(); }}
            options={[{ value: 'selected', label: tr('timeline.shows.selected') }, { value: 'all', label: tr('timeline.shows.all') }]} />
        )}
        <Select size="sm" className="time-speed" label={tr('canvas.time.speed')} value={String(clock.speed)} disabled={!timed} onChange={v => { setStageSpeed(Number(v)); giveBack.chosen(); }}
          options={SPEEDS.map(n => ({ value: String(n), label: `${n}×` }))} />
        <IconButton size="sm" className="time-fold" aria-expanded={!folded} label={title} tip={tr(folded ? 'columns.show' : 'columns.hide', { name: title })}
          icon={folded ? <ChevronUp16Regular /> : <ChevronDown16Regular />} onClick={() => of.fold(!folded)} />
      </div>
      {!folded && (
        <div className="time-body">
          <div className="time-names-head">{tr('timeline.tracks')}</div>
          <div className="time-ruler" data-own-keys>{ruler}</div>
          {(() => {
            const onView = (v: View) => setZoom(Math.abs(v.from - page) < 1e-9 && Math.abs(v.span - fit) < 1e-9 ? null : { from: v.from, span: v.span });
            // Down through the tracks: past the end of the main timeline, its end, the still picture's moment and the playhead.
            const lane = (
              <div className="time-lane" aria-hidden="true">
                <div ref={past} className="time-past" style={{ left: pct(length) }} />
                <div ref={endLine} className="time-end" style={{ left: pct(length) }} />
                <div ref={stillLine} className="time-still" style={{ left: pct(scene.still) }} />
                {timed && <div ref={line} className="time-head" />}
              </div>
            );
            return curves
              ? <CurveView rows={rows} view={view} s={scene} most={most} top={RULER} pad={PAD} onView={onView}>{lane}</CurveView>
              : <DopeSheet rows={rows} view={view} s={scene} most={most} top={RULER} onView={onView}>{lane}</DopeSheet>;
          })()}
        </div>
      )}
    </section>
  );
}

// What the rows of the dope sheet are called: layers and the camera, properties as the panel labels them, effects
// as the layer's list names them, bones by their own names or their chain and their place in it.
function namesOf(s: ProjectScene): Names {
  return {
    holder: id => holderName(id === CAMERA ? '' : id, s),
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
