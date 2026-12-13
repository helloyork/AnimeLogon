// The eyes of the layer the bone tool works on, over the stage (eyespointer.ts): each eye's three lines, smooth curves
// through their points, with eyes that look about the outline of the iris, and the points themselves, which are buttons
// that a drag or the arrow keys move; and the box being drawn to find eyes in. While the skin over them is repaired (eyeslids.ts), instead of all this the brush, the
// place it takes from and the stroke being drawn. Drawn straight in the page, again with every frame, as the other marks are.
import { Fragment, useEffect, useLayoutEffect, useRef, type KeyboardEvent } from 'react';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import type { SceneEye, SceneLayer } from '../types';
import { cx } from '../ui/controls';
import { curveThrough, EYE_LINES, eyeMarquee, eyesOf, eyeSide, IRIS_MARKS, irisesOf, irisRound, lineOf, lookingForEyes, markName, nudgeEyePoint, pickedEye, pickEye, placeOf, useEyes, type EyeLine, type EyeMark } from './eyespointer';
import { penRadius } from './brush';
import { BrushPen } from './BrushPen';
import { dabRepair, findReach, makingLids, repairBrush, repairReach, repairStroke, useLids } from './eyeslids';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt, type Point } from './scenesnap';

const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
const at = (p: Point) => `${p.x.toFixed(1)},${p.y.toFixed(1)}`;
const LINE_WORD: Record<EyeLine, 'eyes.upper' | 'eyes.lash' | 'eyes.lower'> = { upper: 'eyes.upper', lash: 'eyes.lash', lower: 'eyes.lower' };

// Every point of an eye, the corners first.
function marksOf(eye: SceneEye, n: number, irises: boolean): EyeMark[] {
  const corners: EyeMark[] = [0, 1].map(i => ({ eye: n, line: 'corner', at: i }));
  // Those of the iris first, under the others where they meet: the lines say where it can be seen.
  const iris: EyeMark[] = irises && eye.iris ? Array.from({ length: IRIS_MARKS }, (_, i) => ({ eye: n, line: 'iris', at: i })) : [];
  return [...iris, ...corners, ...EYE_LINES.flatMap(line => eye[line].map((_, i): EyeMark => ({ eye: n, line, at: i })))];
}
export function eyePointName(eyes: SceneEye[], m: EyeMark): string {
  const eye = tr(eyeSide(eyes, m.eye) === 'left' ? 'eyes.left' : 'eyes.right');
  if (m.line === 'iris') return m.at ? tr('eyes.iris_point', { eye, n: m.at }) : tr('eyes.iris_center', { eye });
  return m.line === 'corner' ? tr('eyes.corner', { eye, n: m.at + 1 }) : tr('eyes.point', { eye, line: tr(LINE_WORD[m.line]), n: m.at + 1 });
}

export function EyeMarks({ layer, size }: { layer: SceneLayer; size: Size }) {
  useStore();
  useEyes();
  useLids();
  const root = useRef<HTMLDivElement>(null), id = layer.id, eyes = eyesOf(id), picked = pickedEye(id), brush = repairBrush(), irises = irisesOf(id);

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
      if (eye.iris) {
        const d = 'M' + irisRound(eye.iris).map(([x, y]) => at(pointAt(q, x, y))).join('L') + 'Z';
        el.querySelectorAll<SVGPathElement>(`[data-line="${n} iris"]`).forEach(p => p.setAttribute('d', d));
      }
      for (const m of marksOf(eye, n, irises)) {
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
    const out = el.querySelector<SVGElement>('.repair-out'), reach = out && repairReach(id);
    if (out) out.style.display = reach ? '' : 'none';
    if (out && reach) {
      const [l, t, r, b] = reach.part, a = pointAt(q, l, t), across = pointAt(q, r, t), down = pointAt(q, l, b), far = pointAt(q, r, b);
      out.querySelector('image')!.setAttribute('transform', `matrix(${[across.x - a.x, across.y - a.y, down.x - a.x, down.y - a.y, a.x, a.y].map(n => n.toFixed(3)).join(' ')})`);
      // All round the picture, and a pixel over its edge, or a light line would show between the two.
      const x = (a.x + far.x) / 2, y = (a.y + far.y) / 2, less = 1 - 2 / Math.max(4, Math.hypot(far.x - a.x, far.y - a.y) / 1.5);
      const hole = [a, across, far, down].map(p => at({ x: x + (p.x - x) * less, y: y + (p.y - y) * less }));
      out.querySelector('path')!.setAttribute('d', `M-1 -1H${size.width + 1}V${size.height + 1}H-1ZM${hole.join('L')}Z`);
    }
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
  useEffect(() => { if (brush.on) findReach(layer); });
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
          {/* Darker where the brush changes nothing. */}
          <g className="repair-out"><path fillRule="evenodd" /><image href={repairReach(id)?.image} width="1" height="1" preserveAspectRatio="none" /></g>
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
        {eyes.map((eye, n) => (
          <g key={n} className={cx('eye', n === picked && 'on')}>
            {irises && eye.iris && <><path className="line dark" data-line={`${n} iris`} /><path className="line light iris" data-line={`${n} iris`} /></>}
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
      {eyes.map((eye, n) => marksOf(eye, n, irises).map(m => {
        const name = eyePointName(eyes, m);
        return (
          <button key={markName(m)} type="button" data-mark={markName(m)} className={cx('eye-point', m.line, m.line === 'iris' && !m.at && 'middle', n === picked && 'on')} aria-label={name} title={name}
            onFocus={() => pickEye(id, n)} onKeyDown={e => onKey(e, m)} />
        );
      }))}
    </div>
  );
}
