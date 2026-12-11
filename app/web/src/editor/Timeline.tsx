// The timeline docked under the stage and the list of layers. Its line of controls is the time of the
// project's stage (stageclock.ts): back to the start, a frame back, play and pause, a frame on, the moment
// shown, which is pressed to type another, and the speed it plays at. Under that, the tracks: their names in
// a column as wide as the list of layers above it, and beside them a ruler to drag the moment along, with the
// playhead running down through them. Its top edge is dragged to make it higher or lower; drawn down past
// its lowest it folds to its line of controls, as it does on a double click and with its button, and folded
// the ruler is in that line. How it was left is kept (columns.tsx useDock).
//
// The moment and the playhead follow the clock on every frame of the page without going through React, so
// that playing re-renders nothing. The ruler reaches 12 seconds, and 12 more each time the clock goes past
// its end, until the clock is back at the start.
import { ChevronDown16Regular, ChevronLeft16Regular, ChevronRight16Regular, ChevronUp16Regular, Pause16Regular, Play16Regular, Previous16Regular } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useReducer, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr } from '../i18n';
import { motion, pv, subscribePreview } from '../preview';
import { useStore } from '../store';
import { cx, IconButton, Select } from '../ui/controls';
import { DOCK, dockDragged } from './columnwidths';
import type { DockHeld } from './columns';
import { CAMERA, findLayer } from './scene';
import { layerName } from './scenewords';
import { FRAMES, onFrame, playStage, readTime, seekStage, setStageSpeed, SPEEDS, stageFor, stageHeld, stageReach, stageTime, stageToStart, stepStage, timeText, useStageClock } from './stageclock';

// The ruler's reach at the start, and what it grows by.
const SPAN = 12;
// The least room between two numbers on the ruler, in pixels.
const LABEL_ROOM = 44;
const LABEL_STEPS = [1, 2, 5, 10, 15, 30, 60, 120, 300];
// How far a press of an arrow key on the top edge moves it.
const STEP = 16;

// Whether the stage has a time to show: a project's picture that moves, where things may move.
export function stageTimed() {
  return pv.animated && motion();
}

export function Timeline({ of }: { of: DockHeld }) {
  const s = useStore();
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const project = s.project, timed = !!project?.scene && stageTimed(), folded = of.dock.folded;
  if (project) stageFor(project.id);
  // Opened again later, the project starts at 0.
  useEffect(() => () => stageFor(''), []);
  const clock = useStageClock();
  const track = useRef<HTMLDivElement>(null), head = useRef<HTMLDivElement>(null), readout = useRef<HTMLButtonElement>(null), strip = useRef<HTMLDivElement>(null);
  const [span, setSpan] = useState(SPAN);
  const spanRef = useRef(span);
  spanRef.current = span;
  const [width, setWidth] = useState(0);
  // What is being typed in place of the moment, which is pressed to type one.
  const [typing, setTyping] = useState<string | null>(null);
  const typingRef = useRef(false);

  useLayoutEffect(() => {
    const el = track.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setWidth(el.clientWidth));
    ro.observe(el);
    setWidth(el.clientWidth);
    return () => ro.disconnect();
  }, [timed, folded]);

  // The moment and the playhead, each frame.
  useEffect(() => {
    if (!timed) return;
    let frame = 0, said = '', saidIn: Element | null = null, placed = '', placedIn: Element | null = null;
    const follow = () => {
      const t = stageTime(), reach = Math.max(SPAN, Math.ceil(stageReach() / SPAN - 1e-9) * SPAN);
      if (reach !== spanRef.current) setSpan(reach);
      const text = timeText(t), left = `${(Math.min(t, reach) / reach) * 100}%`;
      if (readout.current && (text !== said || readout.current !== saidIn)) {
        readout.current.textContent = said = text;
        saidIn = readout.current;
      }
      if (head.current && (left !== placed || head.current !== placedIn)) {
        head.current.style.left = placed = left;
        placedIn = head.current;
      }
      if (strip.current && stageHeld()) {
        strip.current.setAttribute('aria-valuenow', t.toFixed(2));
        strip.current.setAttribute('aria-valuetext', text);
      }
      frame = requestAnimationFrame(follow);
    };
    follow();
    return () => cancelAnimationFrame(frame);
  }, [timed]);

  if (!project?.scene) return null;

  // The moment under a point of the ruler, on a frame.
  const timeAt = (clientX: number) => {
    const r = track.current!.getBoundingClientRect();
    return onFrame((Math.min(Math.max(clientX - r.left, 0), r.width) / Math.max(1, r.width)) * spanRef.current);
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
  // A moment typed is held there as it is, between frames too; what is not one leaves the clock as it was.
  const typed = (keep: boolean) => {
    if (!typingRef.current) return;
    typingRef.current = false;
    const t = keep && typing !== null ? readTime(typing) : null;
    setTyping(null);
    if (t !== null) seekStage(t);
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
      case 'End': seekStage(spanRef.current); break;
      default: return;
    }
    e.preventDefault();
  };

  // A number every so many seconds, as many as there is room for, and a tick at each second between them; at
  // each half second too where the ruler is wide.
  const perSecond = width / span, every = LABEL_STEPS.find(n => n * perSecond >= LABEL_ROOM) ?? LABEL_STEPS.at(-1)!;
  const tick = perSecond >= 24 ? 0.5 : perSecond >= 4 ? 1 : every;
  const ticks: { at: number; major: boolean }[] = [];
  for (let n = 0; width > 0 && n * tick <= span + 1e-9 && ticks.length < 1000; n++) {
    const at = n * tick;
    ticks.push({ at, major: Math.abs(at / every - Math.round(at / every)) < 1e-9 });
  }
  const playing = clock.playing, title = tr('timeline.title');
  const ruler = (
    <div ref={strip} className="time-strip" role="slider" tabIndex={timed ? 0 : -1} aria-label={tr('canvas.time')} aria-valuemin={0} aria-valuemax={span}
      aria-disabled={!timed || undefined} onPointerDown={onDown} onKeyDown={onKey}>
      <div ref={track} className="time-track">
        {ticks.map(k => (
          <span key={k.at} className={k.major ? 'tick major' : 'tick'} style={{ left: `${(k.at / span) * 100}%` }}>
            {k.major && <i className="num">{k.at}s</i>}
          </span>
        ))}
        {folded && timed && <div ref={head} className="time-head" />}
      </div>
    </div>
  );
  // Until there are tracks of their own, what is selected heads them.
  const at = findLayer(s.sel.inst), owner = at ? layerName(at.layer) : s.sel.inst === CAMERA ? tr('layers.camera') : '';
  return (
    <section className={cx('timeline', folded && 'folded', !timed && 'still')} aria-label={title}>
      {!folded && <DockEdge of={of} />}
      <div className="time-line" data-own-keys>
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
        {folded ? ruler : <span className="grow" />}
        <Select size="sm" className="time-speed" label={tr('canvas.time.speed')} value={String(clock.speed)} disabled={!timed} onChange={v => setStageSpeed(Number(v))}
          options={SPEEDS.map(n => ({ value: String(n), label: `${n}×` }))} />
        <IconButton size="sm" className="time-fold" aria-expanded={!folded} label={title} tip={tr(folded ? 'columns.show' : 'columns.hide', { name: title })}
          icon={folded ? <ChevronUp16Regular /> : <ChevronDown16Regular />} onClick={() => of.fold(!folded)} />
      </div>
      {!folded && (
        <div className="time-body">
          <div className="time-names" role="presentation">
            <div className="time-names-head">{tr('timeline.tracks')}</div>
            {owner && <div className="time-name owner ellipsis" title={owner}>{owner}</div>}
          </div>
          <div className="time-tracks" data-own-keys>
            {ruler}
            <div className="time-rows" aria-hidden="true">{owner && <div className="time-row owner" />}</div>
            {timed && <div className="time-lane" aria-hidden="true"><div ref={head} className="time-head" /></div>}
          </div>
        </div>
      )}
    </section>
  );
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
