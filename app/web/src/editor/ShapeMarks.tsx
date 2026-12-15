// The shape that is edited, over the stage (shapepointer.ts): the deform brush, the upright line a symmetric brush mirrors
// about, and with the vertex tool every vertex of the mesh where the shape takes it, those picked in the accent colour
// with a frame round them whose corners scale them and whose knob turns them. Drawn straight in the page, as the other
// marks are, again with every frame and change.
import { useEffect, useLayoutEffect, useRef } from 'react';
import { t as tr } from '../i18n';
import type { SceneLayer } from '../types';
import { BrushPen } from './BrushPen';
import { useBoneTool } from './bonetool';
import { turned } from './brush';
import { useMeshShown } from './MeshMarks';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt } from './scenesnap';
import { spanOfPicked } from './shapemath';
import { axisPeeked, dabShape, marqueeOf, pickedOf, stagePlaces, usePicked } from './shapepointer';

const DOT = 2, PICKED = 3.25, KNOB = 22;
const BRUSHES = { push: 'bones.shape.push', smooth: 'bones.shape.smooth', restore: 'bones.shape.restore' } as const;
export function ShapeMarks({ layer, size }: { layer: SceneLayer; size: Size }) {
  const tool = useBoneTool(), shape = tool.shape, id = layer.id;
  usePicked();
  useMeshShown();
  const canvas = useRef<HTMLCanvasElement>(null), frame = useRef<SVGSVGElement>(null);
  const scale = Math.min(2, window.devicePixelRatio || 1);
  const vertices = tool.shaping === 'vertices', brush = tool.shaping === 'push' || tool.shaping === 'smooth' || tool.shaping === 'restore';
  const draw = () => {
    const c = canvas.current, g = c?.getContext('2d'), svg = frame.current;
    if (!c || !g || !svg) return;
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.clearRect(0, 0, c.width, c.height);
    const q = boxOf(id, size, true);
    // The line a symmetric brush mirrors about, across the whole box.
    const axis = svg.querySelector<SVGGElement>('.axis');
    if (axis) {
      const on = !!q && ((brush && tool.symmetric) || axisPeeked());
      axis.style.display = on ? '' : 'none';
      if (on) {
        const top = pointAt(q!, tool.axis, 0), bottom = pointAt(q!, tool.axis, 1);
        axis.querySelectorAll('line').forEach(l => {
          l.setAttribute('x1', top.x.toFixed(1));
          l.setAttribute('y1', top.y.toFixed(1));
          l.setAttribute('x2', bottom.x.toFixed(1));
          l.setAttribute('y2', bottom.y.toFixed(1));
        });
        const grip = axis.querySelector<SVGCircleElement>('circle');
        grip?.setAttribute('cx', top.x.toFixed(1));
        grip?.setAttribute('cy', (top.y + 10).toFixed(1));
      }
    }
    const box = svg.querySelector<SVGGElement>('.picked');
    if (box) box.style.display = 'none';
    const m = marqueeOf(id), rect = svg.querySelector<SVGRectElement>('.marquee');
    if (rect) {
      rect.style.display = m ? '' : 'none';
      if (m) {
        rect.setAttribute('x', Math.min(m.from.x, m.to.x).toFixed(1));
        rect.setAttribute('y', Math.min(m.from.y, m.to.y).toFixed(1));
        rect.setAttribute('width', Math.abs(m.to.x - m.from.x).toFixed(1));
        rect.setAttribute('height', Math.abs(m.to.y - m.from.y).toFixed(1));
      }
    }
    if (!vertices || !shape) return;
    const places = stagePlaces(id, shape, size);
    if (!places) return;
    const list = pickedOf(id, shape), on = new Uint8Array(places.length / 2);
    list.forEach(v => { on[v] = 1; });
    g.setTransform(scale, 0, 0, scale, 0, 0);
    g.beginPath();
    for (let v = 0; v < on.length; v++) {
      if (on[v]) continue;
      g.moveTo(places[v * 2] + DOT, places[v * 2 + 1]);
      g.arc(places[v * 2], places[v * 2 + 1], DOT, 0, Math.PI * 2);
    }
    g.fillStyle = 'rgba(255, 255, 255, .9)';
    g.strokeStyle = 'rgba(0, 0, 0, .65)';
    g.lineWidth = 0.75;
    g.fill();
    g.stroke();
    if (!list.length) return;
    g.beginPath();
    for (const v of list) {
      g.moveTo(places[v * 2] + PICKED, places[v * 2 + 1]);
      g.arc(places[v * 2], places[v * 2 + 1], PICKED, 0, Math.PI * 2);
    }
    g.fillStyle = getComputedStyle(c).getPropertyValue('--accent') || '#0a84ff';
    g.strokeStyle = '#fff';
    g.lineWidth = 1;
    g.fill();
    g.stroke();
    // A frame round more than one, to scale and turn them by.
    const span = list.length > 1 ? spanOfPicked(places, list) : null;
    if (!box || !span) return;
    box.style.display = '';
    const pad = 6, l = span.left - pad, t = span.top - pad, r = span.right + pad, b = span.bottom + pad;
    box.querySelectorAll<SVGRectElement>('rect.frame').forEach(f => {
      f.setAttribute('x', l.toFixed(1));
      f.setAttribute('y', t.toFixed(1));
      f.setAttribute('width', (r - l).toFixed(1));
      f.setAttribute('height', (b - t).toFixed(1));
    });
    const corners: Record<string, [number, number]> = { nw: [l, t], ne: [r, t], se: [r, b], sw: [l, b], turn: [(l + r) / 2, t - KNOB] };
    box.querySelectorAll<SVGElement>('[data-mark]').forEach(h => {
      const [x, y] = corners[h.dataset.mark!.slice(7)];
      h.setAttribute('transform', `translate(${x.toFixed(1)} ${y.toFixed(1)})`);
    });
    const stem = box.querySelector<SVGLineElement>('line.stem');
    stem?.setAttribute('x1', ((l + r) / 2).toFixed(1));
    stem?.setAttribute('y1', t.toFixed(1));
    stem?.setAttribute('x2', ((l + r) / 2).toFixed(1));
    stem?.setAttribute('y2', (t - KNOB).toFixed(1));
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  return (
    <>
      <canvas ref={canvas} className="shape-vertices" width={Math.round(size.width * scale)} height={Math.round(size.height * scale)} aria-hidden="true" />
      <svg ref={frame} className="shape-frame" aria-hidden="true">
        <g className="axis">
          <line className="dark" /><line className="light" />
          <circle r="6" data-mark="axis" />
        </g>
        <rect className="marquee" />
        <g className="picked">
          <rect className="frame dark" /><rect className="frame light" />
          <line className="stem" />
          {['nw', 'ne', 'se', 'sw'].map(h => <rect key={h} className="handle" x="-4.5" y="-4.5" width="9" height="9" data-mark={`handle ${h}`} />)}
          <circle className="handle turn" r="5" data-mark="handle turn" />
        </g>
      </svg>
      {brush && shape && (
        <BrushPen layer={id} stage={size} label={tr(BRUSHES[tool.shaping as 'push'])} size={tool.sculpt.size} softness={tool.sculpt.softness}
          less={() => tool.shaping === 'restore' || (tool.shaping === 'smooth' && turned())} press={p => dabShape(id, shape, p, size)} />
      )}
    </>
  );
}
