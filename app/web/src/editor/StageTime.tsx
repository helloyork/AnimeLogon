// The time of the project's stage, in a strip under it (stageclock.ts): back to the start, a frame back, play
// and pause, a frame on, the moment shown, which is pressed to type another, a ruler to drag that moment along,
// and the speed it plays at. Shown while the project's picture moves.
//
// The moment and the playhead follow the clock on every frame of the page without going through React, so
// that playing re-renders nothing. The ruler reaches 12 seconds, and 12 more each time the clock goes past
// its end, until the clock is back at the start.
import { ChevronLeft16Regular, ChevronRight16Regular, Pause16Regular, Play16Regular, Previous16Regular } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useReducer, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr } from '../i18n';
import { motion, pv, subscribePreview } from '../preview';
import { useStore } from '../store';
import { IconButton, Select } from '../ui/controls';
import { FRAMES, onFrame, playStage, seekStage, setStageSpeed, SPEEDS, stageFor, stageHeld, stageReach, readTime, stageTime, stageToStart, stepStage, timeText, useStageClock } from './stageclock';

// The ruler's reach at the start, and what it grows by.
const SPAN = 12;
// The least room between two numbers on the ruler, in pixels.
const LABEL_ROOM = 44;
const LABEL_STEPS = [1, 2, 5, 10, 15, 30, 60, 120, 300];

// Whether the stage has a time to show: a project's picture that moves, where things may move.
export function stageTimed() {
  return pv.animated && motion();
}

export function StageTime() {
  const s = useStore();
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const project = s.project, shown = !!project?.scene && stageTimed();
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
  }, [shown]);

  // The moment and the playhead, each frame.
  useEffect(() => {
    if (!shown) return;
    let frame = 0, said = '', saidIn: Element | null = null, placed = '';
    const follow = () => {
      const t = stageTime(), reach = Math.max(SPAN, Math.ceil(stageReach() / SPAN - 1e-9) * SPAN);
      if (reach !== spanRef.current) setSpan(reach);
      const text = timeText(t), left = `${(Math.min(t, reach) / reach) * 100}%`;
      if (readout.current && (text !== said || readout.current !== saidIn)) {
        readout.current.textContent = said = text;
        saidIn = readout.current;
      }
      if (left !== placed && head.current) head.current.style.left = placed = left;
      if (strip.current && stageHeld()) {
        strip.current.setAttribute('aria-valuenow', t.toFixed(2));
        strip.current.setAttribute('aria-valuetext', text);
      }
      frame = requestAnimationFrame(follow);
    };
    follow();
    return () => cancelAnimationFrame(frame);
  }, [shown]);

  if (!shown) return null;

  // The moment under a point of the ruler, on a frame.
  const timeAt = (clientX: number) => {
    const r = track.current!.getBoundingClientRect();
    return onFrame((Math.min(Math.max(clientX - r.left, 0), r.width) / Math.max(1, r.width)) * spanRef.current);
  };
  // Dragged along the ruler, the stage shows each moment held there; let go, it plays on from the last if it was
  // playing before.
  const onDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0) return;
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
    if (e.altKey || e.ctrlKey || e.metaKey) return;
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
  for (let n = 0; n * tick <= span + 1e-9 && ticks.length < 1000; n++) {
    const at = n * tick;
    ticks.push({ at, major: Math.abs(at / every - Math.round(at / every)) < 1e-9 });
  }
  const playing = clock.playing;
  return (
    <div className="stage-time" data-own-keys>
      <IconButton size="sm" label={tr('canvas.time.start')} tip={tr('canvas.time.start.tip')} icon={<Previous16Regular />} onClick={stageToStart} />
      <IconButton size="sm" label={tr('canvas.time.back')} tip={tr('canvas.time.back.tip')} icon={<ChevronLeft16Regular />} onClick={() => stepStage(-1)} />
      <IconButton size="sm" label={tr(playing ? 'canvas.pause' : 'canvas.play')} icon={playing ? <Pause16Regular /> : <Play16Regular />}
        onClick={() => playStage(!playing)} />
      <IconButton size="sm" label={tr('canvas.time.forward')} tip={tr('canvas.time.forward.tip')} icon={<ChevronRight16Regular />} onClick={() => stepStage(1)} />
      {typing === null ? (
        <button ref={readout} type="button" className="time-now num" title={tr('canvas.time.type')} onClick={() => { typingRef.current = true; setTyping(timeText(stageTime())); }} />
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
      <div ref={strip} className="time-strip" role="slider" tabIndex={0} aria-label={tr('canvas.time')} aria-valuemin={0} aria-valuemax={span}
        onPointerDown={onDown} onKeyDown={onKey}>
        <div ref={track} className="time-track">
          {ticks.map(k => (
            <span key={k.at} className={k.major ? 'tick major' : 'tick'} style={{ left: `${(k.at / span) * 100}%` }}>
              {k.major && <i className="num">{k.at}s</i>}
            </span>
          ))}
          <div ref={head} className="time-head" />
        </div>
      </div>
      <Select size="sm" className="time-speed" label={tr('canvas.time.speed')} value={String(clock.speed)} onChange={v => setStageSpeed(Number(v))}
        options={SPEEDS.map(n => ({ value: String(n), label: `${n}×` }))} />
    </div>
  );
}
