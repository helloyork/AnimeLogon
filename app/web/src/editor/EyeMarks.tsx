// The eyes of the layer the bone tool works on, over the stage (eyespointer.ts): each eye's three lines, smooth curves
// through their points, and the points themselves, which are buttons that a drag or the arrow keys move; and the box
// being drawn to find eyes in. While the skin over them is repaired (eyeslids.ts), instead of all this the brush, the
// place it takes from and the stroke being drawn. Drawn straight in the page, again with every frame, as the other marks are.
import { Fragment, useEffect, useLayoutEffect, useRef, type KeyboardEvent } from 'react';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import type { SceneEye, SceneLayer } from '../types';
import { cx } from '../ui/controls';
import { curveThrough, EYE_LINES, eyeMarquee, eyesOf, eyeSide, lineOf, lookingForEyes, markName, nudgeEyePoint, pickedEye, pickEye, placeOf, useEyes, type EyeLine, type EyeMark } from './eyespointer';
import { penRadius } from './brush';
import { BrushPen } from './BrushPen';
import { dabRepair, makingLids, repairBrush, repairStroke, useLids } from './eyeslids';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt, type Point } from './scenesnap';

const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
const at = (p: Point) => `${p.x.toFixed(1)},${p.y.toFixed(1)}`;
const LINE_WORD: Record<EyeLine, 'eyes.upper' | 'eyes.lash' | 'eyes.lower'> = { upper: 'eyes.upper', lash: 'eyes.lash', lower: 'eyes.lower' };

// Every point of an eye, the corners first.
function marksOf(eye: SceneEye, n: number): EyeMark[] {
  const corners: EyeMark[] = [0, 1].map(i => ({ eye: n, line: 'corner', at: i }));
  return [...corners, ...EYE_LINES.flatMap(line => eye[line].map((_, i): EyeMark => ({ eye: n, line, at: i })))];
}
export function eyePointName(eyes: SceneEye[], m: EyeMark): string {
  const eye = tr(eyeSide(eyes, m.eye) === 'left' ? 'eyes.left' : 'eyes.right');
  return m.line === 'corner' ? tr('eyes.corner', { eye, n: m.at + 1 }) : tr('eyes.point', { eye, line: tr(LINE_WORD[m.line]), n: m.at + 1 });
}

export function EyeMarks({ layer, size }: { layer: SceneLayer; size: Size }) {
  useStore();
  useEyes();
  useLids();
  const root = useRef<HTMLDivElement>(null), id = layer.id, eyes = eyesOf(id), picked = pickedEye(id), brush = repairBrush();

  const draw = () => {
    const el = root.current, q = boxOf(id, size, true);
    if (!el) return;
    el.classList.toggle('gone', !q);
    if (!q) return;
    const now = eyesOf(id);
    now.forEach((eye, n) => {
      for (const line of EYE_LINES) {
        const d = 'M' + curveThrough(lineOf(eye, line).map(([x, y]) => pointAt(q, x, y))).map(at).join('L');
        el.querySelectorAll<SVGPathElement>(`[data-line="${n} ${line}"]`).forEach(p => p.setAttribute('d', d));
      }
      for (const m of marksOf(eye, n)) {
        const [x, y] = placeOf(eye, m), p = pointAt(q, x, y);
        const b = el.querySelector<HTMLElement>(`[data-mark="${markName(m)}"]`);
        if (b) b.style.transform = `translate(${p.x.toFixed(1)}px, ${p.y.toFixed(1)}px)`;
      }
    });
    const m = eyeMarquee(id), rect = el.querySelector<SVGRectElement>('.marquee');
    if (rect) {
      rect.style.display = m ? '' : 'none';
      if (m) {
        rect.setAttribute('x', Math.min(m.from.x, m.to.x).toFixed(1));
        rect.setAttribute('y', Math.min(m.from.y, m.to.y).toFixed(1));
        rect.setAttribute('width', Math.abs(m.to.x - m.from.x).toFixed(1));
        rect.setAttribute('height', Math.abs(m.to.y - m.from.y).toFixed(1));
      }
    }
    el.classList.toggle('looking', lookingForEyes() || makingLids());
    const source = el.querySelector<SVGElement>('.repair-from'), from = repairBrush().from, s = repairStroke(id), path = el.querySelector<SVGPathElement>('.repair-stroke');
    if (source) {
      const p = from && pointAt(q, from[0], from[1]);
      source.style.display = p ? '' : 'none';
      if (p) source.setAttribute('transform', `translate(${p.x.toFixed(1)} ${p.y.toFixed(1)})`);
    }
    if (path) {
      path.setAttribute('d', s ? 'M' + s.points.map(([x, y]) => at(pointAt(q, x, y))).join('L') + (s.points.length < 2 ? 'h0' : '') : '');
      path.setAttribute('stroke-width', (2 * penRadius(id, size, repairBrush().size)).toFixed(1));
    }
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  const onKey = (e: KeyboardEvent, m: EyeMark) => {
    const by = ARROWS[e.key];
    if (!by || e.ctrlKey || e.altKey || e.metaKey) return;
    const n = e.shiftKey ? 10 : 1;
    nudgeEyePoint(layer, m, [by[0] * n, by[1] * n]);
    e.preventDefault();
    e.stopPropagation();
  };

  if (brush.on) {
    return (
      <div ref={root} className="eye-marks repairing">
        <svg aria-hidden="true">
          <path className="repair-stroke" />
          <g className="repair-from"><path className="dark" d="M-7 0H7M0 -7V7" /><path className="light" d="M-7 0H7M0 -7V7" /></g>
        </svg>
        <BrushPen layer={id} stage={size} label={tr('eyes.repair')} size={brush.size} softness={brush.softness} less={() => false} press={(p, other) => dabRepair(layer, p, size, other)} />
      </div>
    );
  }
  return (
    <div ref={root} className="eye-marks">
      <svg aria-hidden="true">
        {eyes.map((_, n) => (
          <g key={n} className={cx('eye', n === picked && 'on')}>
            {EYE_LINES.map(line => (
              <Fragment key={line}>
                <path className="line dark" data-line={`${n} ${line}`} />
                <path className={cx('line light', line)} data-line={`${n} ${line}`} />
              </Fragment>
            ))}
          </g>
        ))}
        <rect className="marquee" />
      </svg>
      {eyes.map((eye, n) => marksOf(eye, n).map(m => {
        const name = eyePointName(eyes, m);
        return (
          <button key={markName(m)} type="button" data-mark={markName(m)} className={cx('eye-point', m.line, n === picked && 'on')} aria-label={name} title={name}
            onFocus={() => pickEye(id, n)} onKeyDown={e => onKey(e, m)} />
        );
      }))}
    </div>
  );
}
