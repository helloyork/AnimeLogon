// The range of the keys selected, along the lower edge of the ruler, over the dope sheet and the curves alike: from the
// first of them to the last. Either end dragged scales them all in time about the other end, the middle moves them;
// what is dragged lands as a key does (snapping.ts), anywhere with Ctrl held. Keys of any number of tracks go as one
// (keydrag.ts), and both views draw them as they go.
import { useEffect, useReducer, useRef, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr } from '../i18n';
import type { ProjectScene } from '../types';
import { cx } from '../ui/controls';
import { keysMoving, moveSelected, onKeysMoving, otherKeys, rangeOf } from './keydrag';
import { keying, useKeying } from './keying';
import { useSmoothLoops } from './loops';
import type { View } from './sheet';
import { snapAt } from './snapping';
import type { TrackRef } from './tracks';

// `refs`: the tracks listed, whose other keys it lands on.
export function KeyRange({ s, view, refs }: { s: ProjectScene; view: View; refs: () => TrackRef[] }) {
  const { selected } = useKeying(), bar = useRef<HTMLDivElement>(null), [, redraw] = useReducer((x: number) => x + 1, 0);
  useSmoothLoops();
  // What it goes over: the keys as they are, or, while they are dragged, as they were, with how far they have gone.
  const was = useRef<[number, number] | null>(null), pivot = useRef(0);
  useEffect(() => onKeysMoving(redraw), []);
  const moving = keysMoving(), range = moving ? was.current ?? rangeOf(selected, moving.before) : rangeOf(selected, s);
  if (!moving) was.current = null;
  if (!range) return null;
  const now = (t: number) => (moving ? (moving.times === 1 ? t + moving.by : pivot.current + (t - pivot.current) * moving.times) : t);
  const from = now(range[0]), to = now(range[1]), pct = (t: number) => `${((t - view.from) / view.span) * 100}%`;

  const down = (what: 'from' | 'to' | 'all') => (e: ReactPointerEvent<HTMLElement>) => {
    if (e.button !== 0 || keysMoving()) return;
    e.preventDefault();
    e.stopPropagation();
    const el = e.currentTarget, x0 = e.clientX, perSecond = view.width / view.span, about = what === 'from' ? range[1] : range[0], taken = what === 'to' ? range[1] : range[0];
    const hand = moveSelected(keying().selected, s, about), others = otherKeys(s, refs(), hand.moving.parts, view.from, view.from + view.span);
    was.current = range;
    pivot.current = about;
    el.setPointerCapture(e.pointerId);
    let begun = false;
    const move = (ev: PointerEvent) => {
      if (!begun && Math.abs(ev.clientX - x0) < 3) return;
      begun = true;
      const { t, on } = snapAt(taken + (ev.clientX - x0) / perSecond, perSecond, others, ev.ctrlKey || ev.metaKey);
      hand.to(what === 'all' ? { by: t - taken, guide: on } : { times: (t - about) / (taken - about), guide: on });
    };
    const up = (ev: PointerEvent) => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      if (!begun) return;
      if (ev.type === 'pointerup') void hand.end();
      else hand.cancel();
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  return (
    <div ref={bar} className={cx('key-range', moving && 'held')} style={{ left: pct(from), width: `${((to - from) / view.span) * 100}%` }} title={tr('timeline.range.tip')} onPointerDown={down('all')}
      onDoubleClick={e => e.stopPropagation()}>
      <i className="grip" onPointerDown={down('from')} />
      <i className="grip end" onPointerDown={down('to')} />
    </div>
  );
}
