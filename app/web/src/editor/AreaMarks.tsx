// An area being made, over the stage: tinted or with the rest darkened, with a line along its edge, the clicks it was picked with, and the
// brush with its size, how far in it is full, and its middle, which says what is meant. To be cut out, the layer's
// picture is drawn here too, still and as sharp as it is, however far the stage is zoomed in.
//
// The canvas covers what can be seen of the stage, and no more: zoomed in, the stage is many times as large.
import { useEffect, useLayoutEffect, useRef, type KeyboardEvent } from 'react';
import { t as tr } from '../i18n';
import { ORIGIN } from '../native';
import { useStore } from '../store';
import { cx } from '../ui/controls';
import { adds, areaRadius, areaShown, boxDrawn, dabArea, penAt, pending, pickAt, pointArea, turned, workOn } from './areapointer';
import { areaRef, useAreaTool, type AreaLook } from './areatool';
import { scene } from './scene';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt, type Point, type Quad } from './scenesnap';

/* --- the picture and the tint --- */
const VERTEX = `#version 300 es
in vec2 place; uniform vec2 origin, across, down; out vec2 at;
void main() { at = place; vec2 p = origin + across * place.x + down * place.y; gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0); }`;
// The picture's bytes are blue, green, red and alpha.
const PICTURE = `#version 300 es
precision highp float; in vec2 at; uniform sampler2D image; out vec4 c;
void main() { vec4 p = texture(image, at); c = vec4(p.bgr * p.a, p.a); }`;
// The line is where the area is half there, a pixel and a half wide however steep its edge is: light with a dark rim.
const TINT = `#version 300 es
precision highp float; in vec2 at; uniform sampler2D image; uniform float tint, dim; out vec4 c;
void main() {
  float m = texture(image, at).r, slope = length(vec2(dFdx(m), dFdy(m)));
  float off = abs(m - 0.5) / max(slope, 0.0001), edge = smoothstep(0.004, 0.02, slope);
  float light = edge * (1.0 - smoothstep(0.5, 1.1, off)), dark = edge * (1.0 - smoothstep(1.4, 2.4, off)) * 0.55;
  vec4 t = vec4(1.0, 0.16, 0.38, 1.0) * (0.5 * m * tint) + vec4(vec3(0.15), 1.0) * (0.66 * (1.0 - m) * dim);
  t = mix(t, vec4(0.0, 0.0, 0.0, 1.0), dark);
  c = mix(t, vec4(1.0), light);
}`;
interface Painter {
  picture(width: number, height: number, bytes: Uint8Array | null): void;
  area(width: number, height: number, part: number[], bytes: Uint8Array): void;
  draw(q: Quad | null, view: DOMRectReadOnly, what: { picture: boolean; area: boolean; look: AreaLook | '' }): void;
  end(): void;
}
function painter(canvas: HTMLCanvasElement): Painter | null {
  const gl = canvas.getContext('webgl2', { premultipliedAlpha: true, antialias: false });
  if (!gl) return null;
  const build = (fragment: string) => {
    const program = gl.createProgram()!;
    for (const [type, text] of [[gl.VERTEX_SHADER, VERTEX], [gl.FRAGMENT_SHADER, fragment]] as const) {
      const s = gl.createShader(type)!;
      gl.shaderSource(s, text);
      gl.compileShader(s);
      gl.attachShader(program, s);
    }
    gl.bindAttribLocation(program, 0, 'place');
    gl.linkProgram(program);
    const at = (name: string) => gl.getUniformLocation(program, name);
    return { program, origin: at('origin'), across: at('across'), down: at('down'), tint: at('tint'), dim: at('dim') };
  };
  const programs = { picture: build(PICTURE), tint: build(TINT) };
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
  gl.enable(gl.BLEND);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  const texture = () => ({ name: gl.createTexture(), width: 0, height: 0, full: false });
  const image = texture(), mask = texture();
  // Smaller ones of each are kept beside it: a large picture on a small stage would flicker without.
  const bind = (t: typeof image, format: number, width: number, height: number) => {
    gl.bindTexture(gl.TEXTURE_2D, t.name);
    if (t.width === width && t.height === height) return;
    gl.deleteTexture(t.name);
    Object.assign(t, { name: gl.createTexture(), width, height, full: false });
    gl.bindTexture(gl.TEXTURE_2D, t.name);
    gl.texStorage2D(gl.TEXTURE_2D, Math.floor(Math.log2(Math.max(width, height))) + 1, format, width, height);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    for (const w of [gl.TEXTURE_WRAP_S, gl.TEXTURE_WRAP_T]) gl.texParameteri(gl.TEXTURE_2D, w, gl.CLAMP_TO_EDGE);
  };
  const put = (p: typeof programs.tint, t: typeof image, q: Quad, v: DOMRectReadOnly) => {
    gl.useProgram(p.program);
    gl.bindTexture(gl.TEXTURE_2D, t.name);
    gl.uniform2f(p.origin, (q[0].x - v.x) / v.width, (q[0].y - v.y) / v.height);
    gl.uniform2f(p.across, (q[1].x - q[0].x) / v.width, (q[1].y - q[0].y) / v.height);
    gl.uniform2f(p.down, (q[3].x - q[0].x) / v.width, (q[3].y - q[0].y) / v.height);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  };
  return {
    picture(width, height, bytes) {
      image.full = !!bytes;
      if (!bytes) return;
      bind(image, gl.RGBA8, width, height);
      gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, bytes);
      gl.generateMipmap(gl.TEXTURE_2D);
      image.full = true;
    },
    area(width, height, part, bytes) {
      bind(mask, gl.R8, width, height);
      gl.texSubImage2D(gl.TEXTURE_2D, 0, part[0], part[1], part[2] - part[0], part[3] - part[1], gl.RED, gl.UNSIGNED_BYTE, bytes);
      gl.generateMipmap(gl.TEXTURE_2D);
      mask.full = true;
    },
    draw(q, view, what) {
      gl.viewport(0, 0, canvas.width, canvas.height);
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);
      if (!q || !view.width || !view.height) return;
      const area = what.area && mask.full;
      // A layer smaller than the stage: what lies beside it is outside the area too, and as dark as TINT makes that.
      if (area && what.look === 'dim') {
        gl.clearColor(0.15 * 0.66, 0.15 * 0.66, 0.15 * 0.66, 0.66);
        gl.clear(gl.COLOR_BUFFER_BIT);
        gl.blendFunc(gl.ZERO, gl.ZERO);
        put(programs.tint, mask, q, view);
        gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      }
      if (what.picture && image.full) put(programs.picture, image, q, view);
      if (!area) return;
      gl.useProgram(programs.tint.program);
      gl.uniform1f(programs.tint.tint, what.look === 'tint' ? 1 : 0);
      gl.uniform1f(programs.tint.dim, what.look === 'dim' ? 1 : 0);
      put(programs.tint, mask, q, view);
    },
    end: () => gl.getExtension('WEBGL_lose_context')?.loseContext(),
  };
}

// What can be seen of the stage, in its own pixels.
function seen(stage: Element, size: Size): DOMRectReadOnly {
  const s = stage.getBoundingClientRect(), w = stage.closest('.well')?.getBoundingClientRect() ?? s;
  const left = Math.max(0, w.left - s.left), top = Math.max(0, w.top - s.top);
  return new DOMRectReadOnly(left, top, Math.max(0, Math.min(size.width, w.right - s.left) - left), Math.max(0, Math.min(size.height, w.bottom - s.top) - top));
}

/* --- over the stage --- */
const ARROWS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
export function AreaMarks({ width, height }: Size) {
  useStore();
  const tool = useAreaTool(), ref = areaRef(), size = { width, height }, s = scene();
  const root = useRef<HTMLDivElement>(null), canvas = useRef<HTMLCanvasElement>(null), by = useRef<Painter>(null), keys = useRef<Point | null>(null);
  const layer = ref?.layer.id ?? '', source = tool.on === 'cut' ? s?.assets.find(a => a.id === ref?.layer.attributes.source) : undefined, pixels = source?.pixels ?? '';
  const clicks = [...(s?.clicks && s.clicks.on === ref?.on && s.clicks.chosen === ref.chosen ? s.clicks.at : []), ...pending()];

  useEffect(() => {
    by.current = painter(canvas.current!);
    return () => {
      by.current?.end();
      by.current = null;
    };
  }, []);
  useEffect(() => {
    if (ref) workOn(ref, (a, part, bytes) => by.current?.area(a.width, a.height, part, bytes));
  }, [ref?.on, ref?.chosen]);
  useEffect(() => () => { workOn(null, null); pointArea(null); }, []);
  useEffect(() => {
    by.current?.picture(0, 0, null);
    if (!source) return;
    const stop = new AbortController();
    fetch(`${ORIGIN}pixels/${pixels}`, { signal: stop.signal }).then(r => r.arrayBuffer()).then(b => {
      if (stop.signal.aborted || b.byteLength !== source.width * source.height * 4) return;
      by.current?.picture(source.width, source.height, new Uint8Array(b));
      latest.current();
    }).catch(() => {});
    return () => stop.abort();
  }, [pixels]);

  const draw = () => {
    const el = root.current, c = canvas.current;
    if (!el || !c) return;
    const q = layer ? boxOf(layer, size, true) : null, v = seen(el, size), scale = window.devicePixelRatio || 1, a = areaShown();
    const w = Math.max(1, Math.round(v.width * scale)), h = Math.max(1, Math.round(v.height * scale));
    if (c.width !== w || c.height !== h) [c.width, c.height] = [w, h];
    c.style.transform = `translate(${v.x}px, ${v.y}px)`;
    c.style.width = `${v.width}px`;
    c.style.height = `${v.height}px`;
    by.current?.draw(q, v, { picture: !!pixels, area: !!a?.width && !a.empty && a.on === ref?.on && a.chosen === ref.chosen, look: tool.shown && tool.on ? tool.view[tool.on] : '' });
    const p = penAt() ?? keys.current, pen = el.querySelector<HTMLElement>('.area-pen')!, r = tool.way === 'pick' ? 0 : areaRadius(layer, size);
    pen.classList.toggle('there', !!penAt());
    pen.classList.toggle('less', tool.way === 'pick' ? turned() || !!(p && ref && !adds(ref, p, size)) : (tool.way === 'erase') !== turned());
    pen.style.setProperty('--r', `${r.toFixed(1)}px`);
    pen.style.setProperty('--full', `${(r * (1 - tool.softness)).toFixed(1)}px`);
    if (p) pen.style.transform = `translate(${p.x.toFixed(1)}px, ${p.y.toFixed(1)}px)`;
    const all = [...clicks.filter(x => !pending().includes(x)), ...pending()];
    el.querySelectorAll<HTMLElement>('.area-click').forEach((e, i) => {
      const at = q && all[i] ? pointAt(q, all[i].x, all[i].y) : null;
      e.hidden = !at;
      if (at) e.style.transform = `translate(${at.x.toFixed(1)}px, ${at.y.toFixed(1)}px)`;
    });
    const b = boxDrawn(), frame = el.querySelector<HTMLElement>('.area-box')!;
    frame.hidden = !b;
    if (b) Object.assign(frame.style, { left: `${Math.min(b.from.x, b.to.x)}px`, top: `${Math.min(b.from.y, b.to.y)}px`, width: `${Math.abs(b.to.x - b.from.x)}px`, height: `${Math.abs(b.to.y - b.from.y)}px` });
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  // Without a pointer: the arrow keys move the pen, the space bar does what a press there does, and with Shift what
  // the right button does.
  const onKey = (e: KeyboardEvent) => {
    const d = ARROWS[e.key], p = keys.current;
    if (!p || !ref || e.ctrlKey || e.altKey || e.metaKey || (!d && e.key !== ' ' && e.key !== 'Enter')) return;
    e.preventDefault();
    e.stopPropagation();
    if (d) keys.current = { x: Math.min(width, Math.max(0, p.x + d[0] * (e.shiftKey ? 20 : 4))), y: Math.min(height, Math.max(0, p.y + d[1] * (e.shiftKey ? 20 : 4))) };
    else if (tool.way === 'pick') void pickAt(ref, p, size, !e.shiftKey && adds(ref, p, size));
    else dabArea(ref, p, size, (tool.way === 'erase') !== e.shiftKey);
    draw();
  };
  return (
    <div ref={root} className="area-marks">
      <canvas ref={canvas} aria-hidden="true" />
      {tool.way === 'pick' && clicks.map((c, i) => <span key={i} className={cx('area-click', !c.inside && 'less')} />)}
      <div className="area-box" hidden />
      <button type="button" className={cx('area-pen', tool.way)} aria-label={tr(tool.way === 'pick' ? 'area.pick' : tool.way === 'erase' ? 'area.erase' : 'area.paint')} onKeyDown={onKey}
        onFocus={() => {
          const q = boxOf(layer, size, true);
          pointArea(null);
          keys.current ??= q && pointAt(q, 0.5, 0.5);
          draw();
        }}>
        {tool.way === 'pick' ? <span className="sign" /> : <span className="full" />}
        <svg className="middle" viewBox="-8.5 -8.5 17 17" aria-hidden="true">
          {['dark', 'light'].map(c => <path key={c} className={c} d={tool.way === 'pick' ? 'M-7.5 0H-3M3 0H7.5M0 -7.5V-3M0 3V7.5M0 0H0' : 'M-3.5 0H3.5M0 -3.5V3.5'} />)}
        </svg>
      </button>
    </div>
  );
}
