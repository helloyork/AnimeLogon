// The bones of the layer that is worked on, over the stage: each a tapered shape from its joint to the next, in the
// accent colour for the chain that is selected, and the line that is being drawn. They move with every frame,
// straight in the page, as the other marks do (SceneMarks.tsx). A joint is a button: the arrow keys move it. To
// draw without a pointer there is a mark the arrow keys move and Enter sets points with. Where bones are posed, the
// one that is picked has a ring about its head to turn it by, and while one is held, how it lay is drawn under it.
import { useEffect, useLayoutEffect, useRef, type KeyboardEvent } from 'react';
import { t as tr } from '../i18n';
import { getState, select, useStore } from '../store';
import type { BoneChain } from '../types';
import { cx } from '../ui/controls';
import { bonesOn, cancelLine, dropPoint, drawn, endLine, joinBones, nudgeJoint, pointAtBones, setPoint, shownHeads, shownJoints, splitBone } from './bonepointer';
import { removeChain } from './bonehand';
import { boneTool, setBoneTool, useBoneTool } from './bonetool';
import { boneLabel } from './bonetree';
import { nudgePose, posedBone, poseHeld } from './posing';
import { EyeMarks } from './EyeMarks';
import { MeshMarks } from './MeshMarks';
import { ShapeMarks } from './ShapeMarks';
import { WeightMarks } from './BoneWeights';
import { boneLayer, holds } from './rig';
import { chainPart, chainsOf } from './scene';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { mix, pointAt, type Point, type Quad } from './scenesnap';

const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
const at = (p: Point) => `${p.x.toFixed(1)} ${p.y.toFixed(1)}`;
// Widest a little after its joint, and pointed at the next.
function shape(a: Point, b: Point): string {
  const long = Math.hypot(b.x - a.x, b.y - a.y) || 1, wide = Math.min(7, Math.max(3, long * 0.11)), m = mix(a, b, Math.min(0.5, Math.max(0.14, 7 / long)));
  const nx = (-(b.y - a.y) / long) * wide, ny = ((b.x - a.x) / long) * wide;
  return `M${at(a)}L${at({ x: m.x + nx, y: m.y + ny })}L${at(b)}L${at({ x: m.x - nx, y: m.y - ny })}Z`;
}

// How large the ring is on the stage, in pixels.
const RING = 30;

export function BoneMarks({ width, height }: Size) {
  const s = useStore(), tool = useBoneTool();
  const root = useRef<HTMLDivElement>(null);
  const layer = boneLayer(), chains = chainsOf(layer), picked = chainPart(s.sel.part), id = layer?.id ?? '', size = { width, height };
  const posing = tool.mode === 'pose', posed = posing ? posedBone()?.bone ?? null : null;
  const hover = s.hover?.inst === id ? s.hover.pk : null;
  useEffect(() => { bonesOn(id); }, [id, tool.mode, tool.mesh, tool.shape, tool.shaping]);
  useEffect(() => () => bonesOn(''), []);
  // The one selected is over the others.
  const order = [...chains.filter(c => c.id !== picked), ...chains.filter(c => c.id === picked)];

  const draw = () => {
    const el = root.current, q: Quad | null = id ? boxOf(id, size, true) : null;
    if (!el) return;
    el.classList.toggle('gone', !q);
    if (!q) return;
    const place = (j: number[]) => pointAt(q, j[0], j[1]), find = <T extends Element>(mark: string) => el.querySelectorAll<T>(`[data-mark="${mark}"]`);
    for (const c of chains) {
      const joints = shownJoints(id, c).map(place);
      joints.forEach((p, i) => {
        find<HTMLElement>(`joint ${c.id} ${i}`).forEach(b => { b.style.transform = `translate(${p.x.toFixed(1)}px, ${p.y.toFixed(1)}px)`; });
      });
      shownHeads(id, c, shownJoints(id, c)).map(place).forEach((p, i) => {
        find<SVGPathElement>(`bone ${c.id} ${i}`).forEach(b => b.setAttribute('d', shape(p, joints[i + 1])));
        find<SVGCircleElement>(`ring ${c.id} ${i}`).forEach(r => { r.setAttribute('cx', p.x.toFixed(1)); r.setAttribute('cy', p.y.toFixed(1)); });
      });
    }
    const held = poseHeld();
    el.querySelector('.ghosts')!.setAttribute('d', held?.layer === id ? held.ghosts.map(g => `M${at(place(g.head))}L${at(place(g.tail))}`).join('') : '');
    const l = drawn(), shown = l?.layer === id ? [...l.points, ...(l.next ? [l.next] : [])].map(place) : [];
    el.querySelectorAll('.line').forEach(p => p.setAttribute('points', shown.map(at).join(' ')));
    el.querySelector('.dots')!.setAttribute('d', l?.byHand ? '' : shown.slice(0, l?.points.length).map(p => `M${at(p)}h0`).join(''));
    el.classList.toggle('sent', !!l?.sent);
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  const onJoint = (e: KeyboardEvent, c: BoneChain, n: number) => {
    const by = ARROWS[e.key], go = (to: number) => root.current?.querySelector<HTMLElement>(`[data-mark="joint ${c.id} ${to}"]`)?.focus();
    if (e.ctrlKey || e.altKey || e.metaKey || !layer) return;
    // Posing, the arrow keys turn or move the bone that ends here, and the rest is the page's.
    if (posing && !by) return;
    if (by && posing) nudgePose({ x: by[0] * (e.shiftKey ? 10 : 1), y: by[1] * (e.shiftKey ? 10 : 1) }, size);
    else if (by) nudgeJoint(id, c, n, { x: by[0] * (e.shiftKey ? 10 : 1), y: by[1] * (e.shiftKey ? 10 : 1) }, size);
    else if (e.key === 'Delete' || e.key === 'Backspace') {
      if (c.joints.length > 2) void joinBones(id, c.id, n).then(() => go(Math.max(0, n - 1)));
      else void removeChain(layer, c.id);
    } else if (e.key === 'Insert') void splitBone(id, c.id, Math.min(n, c.joints.length - 2)).then(() => go(n + 1));
    else return;
    e.preventDefault();
    e.stopPropagation();
  };

  return (
    <div ref={root} className={cx('bone-marks', tool.mode, chains.some(c => c.id === picked && !holds(c)) && 'some')}>
      {tool.mode === 'weights' && layer && <WeightMarks layer={layer} size={size} />}
      {/* Its points are where they are at rest, and so nowhere near those of a pose. */}
      {tool.mesh && !posing && layer && <MeshMarks layer={layer} size={size} />}
      {tool.mode === 'shapes' && layer && <ShapeMarks layer={layer} size={size} />}
      {tool.mode === 'shapes' && tool.shaping === 'eyes' && layer && <EyeMarks layer={layer} size={size} />}
      <svg aria-hidden="true">
        {order.map(c => (
          <g key={c.id} className={cx('chain', c.id === picked && 'on', c.id === hover && 'hover', holds(c) && 'holds')} onPointerEnter={() => pointAtBones(true)} onPointerLeave={() => pointAtBones(false)}>
            {c.joints.slice(1).map((_, i) => <path key={i} data-mark={`bone ${c.id} ${i}`} className={posed?.chain === c.id && posed.at === i ? 'picked' : undefined} />)}
          </g>
        ))}
        <path className="ghosts" />
        {posed && tool.way === 'turn' && <circle className="ring under" r={RING} data-mark={`ring ${posed.chain} ${posed.at}`} />}
        {posed && tool.way === 'turn' && <circle className="ring" r={RING} data-mark={`ring ${posed.chain} ${posed.at}`} />}
        <polyline className="line dark" /><polyline className="line light" /><path className="dots" />
      </svg>
      {order.map(c => c.joints.map((_, i) => (
        <button key={`${c.id} ${i}`} type="button" data-mark={`joint ${c.id} ${i}`} tabIndex={c.id === picked && (tool.mode === 'adjust' || (posing && i > 0)) ? 0 : -1}
          className={cx('joint', c.id === picked && 'on', c.id === picked && tool.joint === i && 'picked', holds(c) && 'holds')} aria-label={posing ? boneLabel(c, Math.max(0, i - 1)) : tr('bones.joint', { name: c.name, n: i + 1 })}
          onPointerEnter={() => pointAtBones(true)} onPointerLeave={() => pointAtBones(false)}
          onFocus={() => {
            if (chainPart(getState().sel.part) !== c.id) select(id, 'bone:' + c.id);
            setBoneTool(boneTool().mode === 'pose' ? { bone: Math.max(0, i - 1) } : { joint: i, bone: Math.max(0, i - 1) });
          }} onKeyDown={e => onJoint(e, c, i)} />
      )))}
      {tool.mode === 'add' && layer && <Pen size={size} layer={id} />}
    </div>
  );
}

// Where the keyboard draws: in the middle of the layer to begin with.
function Pen({ size, layer }: { size: Size; layer: string }) {
  const el = useRef<HTMLButtonElement>(null), place = useRef<Point | null>(null);
  const put = () => {
    const q = boxOf(layer, size, true);
    place.current ??= q && pointAt(q, 0.5, 0.5);
    const p = place.current;
    if (p && el.current) el.current.style.transform = `translate(${p.x}px, ${p.y}px)`;
  };
  return (
    <button ref={el} type="button" className="pen" aria-label={tr('bones.pen')} onFocus={put} onBlur={() => cancelLine()} onKeyDown={e => {
      const by = ARROWS[e.key], p = place.current;
      if (!p || e.ctrlKey || e.altKey || e.metaKey) return;
      if (by) {
        const step = e.shiftKey ? 20 : 4;
        place.current = { x: Math.min(size.width, Math.max(0, p.x + by[0] * step)), y: Math.min(size.height, Math.max(0, p.y + by[1] * step)) };
        put();
      } else if (e.key === ' ') setPoint(p, size);
      else if (e.key === 'Enter') {
        if (drawn()) {
          setPoint(p, size);
          void endLine();
        } else setPoint(p, size);
      } else if (e.key === 'Backspace' ? !dropPoint() : e.key !== 'Escape' || !cancelLine()) return;
      e.preventDefault();
      e.stopPropagation();
    }} />
  );
}
