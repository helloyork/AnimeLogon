// The brush as it is seen over the stage (brush.ts): a ring as large as it, a thin one where it is full, and a cross at
// its middle; while it picks, a larger cross and a sign. It is a button, for the keyboard: the arrow keys move it, the
// space bar does what a press there does, and with Shift what the right button does.
import { useEffect, useLayoutEffect, useRef, type KeyboardEvent } from 'react';
import { cx } from '../ui/controls';
import { penAt, penRadius, pointPen } from './brush';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt, type Point } from './scenesnap';

const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
interface Props {
  layer: string;
  stage: Size;
  label: string;
  picks?: boolean;
  size: number;
  softness?: number;                    // without one, it is full only at its middle
  less: (p: Point | null) => boolean;   // whether a press there takes away
  press: (p: Point, other: boolean) => void;
  // What a stroke does, beside the ring, in the colour it paints: so a brush is not taken for the cross a line is
  // drawn with in the bone tool's other modes.
  does?: () => 'raise' | 'lower' | 'smooth';
}
export function BrushPen({ layer, stage, label, picks = false, size, softness, less, press, does }: Props) {
  const pen = useRef<HTMLButtonElement>(null), keys = useRef<Point | null>(null);
  const draw = () => {
    const el = pen.current, p = penAt() ?? keys.current, r = picks ? 0 : penRadius(layer, stage, size);
    if (!el) return;
    el.classList.toggle('there', !!penAt());
    el.classList.toggle('less', less(p));
    if (does) el.dataset.does = does();
    el.style.setProperty('--r', `${r.toFixed(1)}px`);
    el.style.setProperty('--full', `${(r * (1 - (softness ?? 1))).toFixed(1)}px`);
    if (p) el.style.transform = `translate(${p.x.toFixed(1)}px, ${p.y.toFixed(1)}px)`;
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);
  useEffect(() => () => pointPen(null), []);

  const onKey = (e: KeyboardEvent) => {
    const d = ARROWS[e.key], p = keys.current, step = e.shiftKey ? 20 : 4;
    if (!p || e.ctrlKey || e.altKey || e.metaKey || (!d && e.key !== ' ' && e.key !== 'Enter')) return;
    e.preventDefault();
    e.stopPropagation();
    if (d) keys.current = { x: Math.min(stage.width, Math.max(0, p.x + d[0] * step)), y: Math.min(stage.height, Math.max(0, p.y + d[1] * step)) };
    else press(p, e.shiftKey);
    draw();
  };
  return (
    <button ref={pen} type="button" className={cx('brush-pen', picks && 'pick')} aria-label={label} onKeyDown={onKey}
      onFocus={() => {
        const q = boxOf(layer, stage, true);
        keys.current ??= q && pointAt(q, 0.5, 0.5);
        pointPen(null);
      }}>
      {picks ? <span className="sign" /> : softness !== undefined && <span className="full" />}
      {does && <span className="does" />}
      <svg className="middle" viewBox="-8.5 -8.5 17 17" aria-hidden="true">
        {['dark', 'light'].map(c => <path key={c} className={c} d={picks ? 'M-7.5 0H-3M3 0H7.5M0 -7.5V-3M0 3V7.5M0 0H0' : 'M-3.5 0H3.5M0 -3.5V3.5'} />)}
      </svg>
    </button>
  );
}
