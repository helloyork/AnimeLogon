// Painting weights: over the stage the weights of the chain that is selected as colours, from blue for a little over
// green and yellow to red for all of it, and the brush; in the right column what the brush is set to and the chains
// it leaves alone.
import { useEffect, useLayoutEffect, useRef, type KeyboardEvent } from 'react';
import { LockClosed16Regular, LockOpen16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import type { BoneChain, SceneLayer } from '../types';
import { Button, cx, NumberInput, Slider } from '../ui/controls';
import { setBoneTool, useBoneTool } from './bonetool';
import { brushAt, brushRadius, dab, pointBrush, showWeights, weights, type Weights } from './weightbrush';
import { Prop } from './fields';
import { bend } from './rig';
import { chainOf, chainsOf, scene } from './scene';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt, type Point, type Quad } from './scenesnap';
import { Section, useSections } from './sections';

/* --- the colours --- */
const VERTEX = `attribute vec2 place; attribute float weight; uniform vec2 origin, across, down; varying float w;
void main() { w = weight; vec2 p = origin + across * place.x + down * place.y; gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0); }`;
const FRAGMENT = `precision mediump float; varying float w;
void main() {
  vec3 c = clamp(vec3(min(4.0 * w - 2.0, 1.0), min(4.0 * w, 4.0 - 4.0 * w), 2.0 - 4.0 * w), 0.0, 1.0);
  float a = 0.66 * smoothstep(0.0, 0.08, w);
  gl_FragColor = vec4(c * a, a);
}`;
// Draws what is shown into a canvas. What is uploaded stays until the weights are others.
function painter(canvas: HTMLCanvasElement) {
  const gl = canvas.getContext('webgl', { premultipliedAlpha: true, antialias: true });
  if (!gl) return null;
  const program = gl.createProgram()!;
  for (const [type, text] of [[gl.VERTEX_SHADER, VERTEX], [gl.FRAGMENT_SHADER, FRAGMENT]] as const) {
    const s = gl.createShader(type)!;
    gl.shaderSource(s, text);
    gl.compileShader(s);
    gl.attachShader(program, s);
  }
  gl.linkProgram(program);
  gl.useProgram(program);
  const buffers = [gl.createBuffer(), gl.createBuffer(), gl.createBuffer()], place = gl.getAttribLocation(program, 'place'), weight = gl.getAttribLocation(program, 'weight');
  const at = (name: string) => gl.getUniformLocation(program, name), origin = at('origin'), across = at('across'), down = at('down');
  gl.enableVertexAttribArray(place);
  gl.enableVertexAttribArray(weight);
  let mesh: Weights['mesh'] | null = null, values: Uint8Array | null = null;
  return {
    draw(w: Weights | null, q: Quad | null, size: Size) {
      gl.viewport(0, 0, canvas.width, canvas.height);
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);
      if (!w || !q) return;
      if (w.mesh !== mesh) {
        mesh = w.mesh;
        gl.bindBuffer(gl.ARRAY_BUFFER, buffers[0]);
        gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(mesh.points), gl.STATIC_DRAW);
        gl.vertexAttribPointer(place, 2, gl.FLOAT, false, 0, 0);
        gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, buffers[2]);
        gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, new Uint16Array(mesh.triangles), gl.STATIC_DRAW);
      }
      if (w.values !== values) {
        values = w.values;
        gl.bindBuffer(gl.ARRAY_BUFFER, buffers[1]);
        gl.bufferData(gl.ARRAY_BUFFER, values, gl.DYNAMIC_DRAW);
        gl.vertexAttribPointer(weight, 1, gl.UNSIGNED_BYTE, true, 0, 0);
      }
      gl.uniform2f(origin, q[0].x / size.width, q[0].y / size.height);
      gl.uniform2f(across, (q[1].x - q[0].x) / size.width, (q[1].y - q[0].y) / size.height);
      gl.uniform2f(down, (q[3].x - q[0].x) / size.width, (q[3].y - q[0].y) / size.height);
      gl.drawElements(gl.TRIANGLES, mesh.triangles.length, gl.UNSIGNED_SHORT, 0);
    },
    end: () => gl.getExtension('WEBGL_lose_context')?.loseContext(),
  };
}

/* --- over the stage --- */
const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
export function WeightMarks({ layer, size }: { layer: SceneLayer; size: Size }) {
  const s = useStore(), tool = useBoneTool(), chain = chainOf(layer, s.sel.part)?.id ?? '';
  const rig = scene()?.assets.find(a => a.id === layer.attributes.rig)?.pixels ?? '';
  const canvas = useRef<HTMLCanvasElement>(null), ring = useRef<HTMLButtonElement>(null), by = useRef<ReturnType<typeof painter>>(null), keys = useRef<Point | null>(null);
  const scale = Math.min(2, window.devicePixelRatio || 1);
  useEffect(() => { void showWeights(layer.id, chain, rig); }, [layer.id, chain, rig]);
  useEffect(() => () => { void showWeights('', '', ''); pointBrush(null); }, []);
  useEffect(() => {
    by.current = painter(canvas.current!);
    latest.current();
    return () => { by.current?.end(); };
  }, []);
  const draw = () => {
    const w = weights(), p = brushAt() ?? keys.current, r = brushRadius(layer.id, size), b = ring.current;
    by.current?.draw(w?.layer === layer.id && w.chain === chain ? w : null, boxOf(layer.id, size, true), size);
    if (!b) return;
    b.classList.toggle('there', !!brushAt());
    b.style.width = b.style.height = `${(r * 2).toFixed(1)}px`;
    if (p) b.style.transform = `translate(${(p.x - r).toFixed(1)}px, ${(p.y - r).toFixed(1)}px)`;
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  // Without a pointer: the arrow keys move the brush, the space bar paints where it is.
  const onKey = (e: KeyboardEvent) => {
    const d = ARROWS[e.key], p = keys.current;
    if (!p || e.ctrlKey || e.altKey || e.metaKey || (!d && e.key !== ' ' && e.key !== 'Enter')) return;
    e.preventDefault();
    e.stopPropagation();
    if (d) keys.current = { x: Math.min(size.width, Math.max(0, p.x + d[0] * (e.shiftKey ? 20 : 4))), y: Math.min(size.height, Math.max(0, p.y + d[1] * (e.shiftKey ? 20 : 4))) };
    else if (chain) dab(layer.id, chain, p, size);
    draw();
  };
  return (
    <>
      <canvas ref={canvas} className="weights" width={Math.round(size.width * scale)} height={Math.round(size.height * scale)} aria-hidden="true" />
      <button ref={ring} type="button" className={cx('brush', tool.brush)} aria-label={tr('bones.brush')} onKeyDown={onKey}
        onFocus={() => {
          const q = boxOf(layer.id, size, true);
          pointBrush(null);
          keys.current ??= q && pointAt(q, 0.5, 0.5);
          draw();
        }} />
    </>
  );
}

/* --- in the right column --- */
function Amount({ id, label, value, min, max, set }: { id: string; label: string; value: number; min: number; max: number; set: (v: number) => void }) {
  return (
    <Prop id={id} label={label} summary={`${Math.round(value * 100)} %`}>
      <Slider id={id} label={label} min={min} max={max} step={0.01} value={value} onChange={set} onDone={() => {}} />
      <NumberInput label={label} value={Math.round(value * 100)} min={min * 100} max={max * 100} step={1} digits={0} unit="%" onCommit={v => set(v / 100)} />
    </Prop>
  );
}
export function WeightSections({ layer, chain }: { layer: SceneLayer; chain: BoneChain }) {
  const tool = useBoneTool(), sections = useSections('weights', ['brush', 'locked']), others = chainsOf(layer).filter(c => c.id !== chain.id);
  const turn = (id: string) => setBoneTool({ locked: tool.locked.includes(id) ? tool.locked.filter(x => x !== id) : [...tool.locked, id] });
  return (
    <>
      <Section value="brush" title={tr('bones.brush')} sections={sections}>
        <div className="props">
          <Amount id="brush-size" label={tr('bones.brush.size')} value={tool.size} min={0.01} max={0.3} set={size => setBoneTool({ size })} />
          <Amount id="brush-strength" label={tr('bones.brush.strength')} value={tool.strength} min={0.05} max={1} set={strength => setBoneTool({ strength })} />
        </div>
        <Button size="sm" className="in-section" onClick={() => void bend(layer.id, [{ do: 'unpaint' }])}>{tr('bones.weights.reset')}</Button>
      </Section>
      {others.length > 0 && (
        <Section value="locked" title={tr('bones.locked')} sections={sections}>
          <div className="locks">
            {others.map(c => {
              const on = tool.locked.includes(c.id);
              return (
                <button key={c.id} type="button" className={cx('lock-row', on && 'on')} role="switch" aria-checked={on} onClick={() => turn(c.id)}>
                  <span className="ellipsis">{c.name}</span>
                  {on ? <LockClosed16Regular /> : <LockOpen16Regular />}
                </button>
              );
            })}
          </div>
        </Section>
      )}
    </>
  );
}
