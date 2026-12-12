// The marks of the project's picture on the stage: the outline of the layer pointed at, the box of what is
// selected with its handles, the point an effect starts from, and while dragging the lines a layer is drawn to.
// They are moved with every frame, straight in the page, so that React has nothing to do sixty times a second.
import { useEffect, useLayoutEffect, useRef } from 'react';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import { cx } from '../ui/controls';
import { HorizonMarks } from './HorizonMarks';
import { unwritten, chosen, effectInfo, effectOf, findLayer, isGround } from './scene';
import { boxOf, fills, handlePoint, HANDLES, nowDoing, onPlaces, type Size } from './scenepointer';
import { cutEdges, mix, pointAt, spanOf, type Line, type Quad } from './scenesnap';
import { valueName } from './scenewords';

const CURSORS = ['ew-resize', 'nwse-resize', 'ns-resize', 'nesw-resize'];
const POINTS: Record<string, number> = { e: 0, se: 45, s: 90, sw: 135, w: 180, nw: 225, n: 270, ne: 315 };
const points = (q: Quad) => q.map(p => `${p.x.toFixed(1)},${p.y.toFixed(1)}`).join(' ');
// Each line twice, dark under light, to be seen on any picture.
const lines = (ls: Line[]) => ls.flatMap(l => ['dark', 'light'].map(c => {
  const line = document.createElementNS('http://www.w3.org/2000/svg', 'line');
  line.setAttribute('class', c);
  for (const [k, n] of Object.entries(l)) line.setAttribute(k, String(n));
  return line;
}));

export function SceneMarks({ width, height }: Size) {
  const s = useStore();
  const root = useRef<HTMLDivElement>(null);
  const layer = findLayer(s.sel.inst)?.layer, effect = effectOf(layer, s.sel.part), ids = effect ? [] : chosen().filter(id => !isGround(id) && !fills(id));
  // Handles for one layer that has a place of its own; the point, or the horizon, of an effect that has one.
  const single = ids.length === 1 && chosen().length === 1;
  const pair = effect && effectInfo(effect.type)?.params.find(a => a.type === 'pair'), value = pair && layer ? effect.params[pair.name] ?? unwritten(pair, {}) : '';
  const over = s.hover && findLayer(s.hover.inst) && !ids.includes(s.hover.inst) && !isGround(s.hover.inst) ? s.hover.inst : null;

  const draw = () => {
    const el = root.current;
    if (!el) return;
    const size = { width, height };
    const shape = (sel: string, q: Quad | null) => el.querySelectorAll<SVGPolygonElement>(sel).forEach(p => {
      p.style.display = q ? '' : 'none';
      if (q) p.setAttribute('points', points(q));
    });
    shape('.hov', over ? boxOf(over, size, true) : null);
    ids.forEach(id => shape(`[data-sel="${CSS.escape(id)}"]`, boxOf(id, size)));
    const q = single ? boxOf(ids[0], size) : null;
    // Where a selected box, or the one pointed at, goes on past what is seen of the stage, dashes along the view's edge
    // close it.
    const well = el.closest('.well')?.getBoundingClientRect(), at = el.getBoundingClientRect();
    const seen = well && { left: well.left - at.left + 1, top: well.top - at.top + 1, right: well.right - at.left - 1, bottom: well.bottom - at.top - 1 };
    const cut = (b: Quad | null): Line[] => (seen && b ? cutEdges(b, seen) : []);
    el.querySelector<SVGGElement>('.cut.hov-cut')!.replaceChildren(...lines(over ? cut(boxOf(over, size, true)) : []));
    el.querySelector<SVGGElement>('.cut.sel-cut')!.replaceChildren(...lines(ids.flatMap(id => cut(boxOf(id, size)))));
    const put = (e: HTMLElement, x: number, y: number) => { e.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)`; };
    if (q) {
      const turn = (Math.atan2(q[1].y - q[0].y, q[1].x - q[0].x) * 180) / Math.PI;
      el.querySelectorAll<HTMLElement>('[data-layer-handle]').forEach(h => {
        const name = h.dataset.layerHandle!;
        if (name === 'turn') {
          // Outside the top side, away from the middle.
          const top = mix(q[0], q[1]), low = mix(q[3], q[2]), far = Math.hypot(top.x - low.x, top.y - low.y) || 1;
          return put(h, top.x + ((top.x - low.x) / far) * 24, top.y + ((top.y - low.y) / far) * 24);
        }
        const p = handlePoint(q, name);
        h.style.cursor = CURSORS[((Math.round((POINTS[name] + turn) / 45) % 4) + 4) % 4];
        put(h, p.x, p.y);
      });
    }
    el.querySelectorAll<HTMLElement>('[data-layer-handle]').forEach(h => { h.style.display = q ? '' : 'none'; });
    const dot = el.querySelector<HTMLElement>('[data-layer-point]'), box = layer ? boxOf(layer.id, size, true) : null;
    if (dot) {
      dot.style.display = box ? '' : 'none';
      if (box) {
        const [u, v] = value.split(' ').map(Number), p = pointAt(box, u, v);
        put(dot, p.x, p.y);
      }
    }
    const d = nowDoing();
    el.querySelector<SVGGElement>('.lines')!.replaceChildren(...lines(d?.lines ?? []));
    const why = el.querySelector<HTMLElement>('.why')!;
    why.hidden = !d?.why;
    if (d?.why) {
      const b = q ? spanOf(q) : { left: d.at.x, bottom: d.at.y };
      why.textContent = d.why;
      why.style.left = `${Math.min(Math.max(8, d.at.x + 12), width - 320)}px`;
      why.style.top = `${Math.min(Math.max(8, Math.min(d.at.y + 16, b.bottom + 200)), height - 48)}px`;
    }
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  return (
    <div ref={root} className="scene-marks">
      <svg aria-hidden="true">
        <polygon className="hov dark" /><polygon className="hov light" /><g className="cut hov-cut" />
        {ids.map(id => <g key={id}><polygon data-sel={id} className="dark" /><polygon data-sel={id} className="sel" /></g>)}
        <g className="cut sel-cut" />
        <g className="lines" />
      </svg>
      {single && HANDLES.map(h => <span key={h} data-layer-handle={h} className="handle" />)}
      {single && <span data-layer-handle="turn" className="handle turn" title={tr('canvas.rotate_hint')} />}
      {pair?.name === 'horizon' && layer && effect && !value.startsWith('$') && <HorizonMarks key={effect.id} layer={layer} effect={effect} name={pair.name} value={value} width={width} height={height} />}
      {pair && pair.name !== 'horizon' && layer && effect && (
        <span data-layer-point={`${layer.id} ${effect.id} ${pair.name}`} className={cx('handle', 'point')} title={valueName(effect.type, pair.name)} />
      )}
      <div className="why" role="status" hidden />
    </div>
  );
}
