// An area being made, over the stage: tinted or with the rest darkened, with a line along its edge, the clicks it was
// picked with, and the brush. To be cut out, the layer's picture is drawn here too, still and as sharp as it is,
// however far the stage is zoomed in.
//
// The canvas covers what can be seen of the stage, and no more: zoomed in, the stage is many times as large.
import { useEffect, useLayoutEffect, useRef } from 'react';
import { t as tr } from '../i18n';
import { ORIGIN } from '../native';
import { useStore } from '../store';
import { cx } from '../ui/controls';
import { areaShown, boxDrawn, dabArea, pending, pickAt, workOn } from './areapointer';
import { areaRef, sameArea, useAreaTool, type AreaLook } from './areatool';
import { altHeld, turned } from './brush';
import { useBoneTool } from './bonetool';
import { BrushPen } from './BrushPen';
import { scene } from './scene';
import { boxOf, onPlaces, type Size } from './scenepointer';
import { pointAt, type Quad } from './scenesnap';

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
precision highp float; in vec2 at; uniform sampler2D image; uniform float tint, dim; uniform vec3 color; out vec4 c;
void main() {
  float m = texture(image, at).r, slope = length(vec2(dFdx(m), dFdy(m)));
  float off = abs(m - 0.5) / max(slope, 0.0001), edge = smoothstep(0.004, 0.02, slope);
  float light = edge * (1.0 - smoothstep(0.5, 1.1, off)), dark = edge * (1.0 - smoothstep(1.4, 2.4, off)) * 0.55;
  vec4 t = vec4(color, 1.0) * (0.5 * m * tint) + vec4(vec3(0.15), 1.0) * (0.66 * (1.0 - m) * dim);
  t = mix(t, vec4(0.0, 0.0, 0.0, 1.0), dark);
  c = mix(t, vec4(1.0), light);
}`;
// The tint of an area; of what is to stay still under a mesh, a cool one, so that the two masks of a mesh are told apart.
const AREA_COLOR = [1, 0.16, 0.38], STILL_COLOR = [0.1, 0.62, 1];
interface Painter {
  picture(width: number, height: number, bytes: Uint8Array | null): void;
  area(width: number, height: number, part: number[], bytes: Uint8Array): void;
  draw(q: Quad | null, view: DOMRectReadOnly, what: { picture: boolean; area: boolean; look: AreaLook | ''; color?: readonly number[] }): void;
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
    return { program, origin: at('origin'), across: at('across'), down: at('down'), tint: at('tint'), dim: at('dim'), color: at('color') };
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
        gl.useProgram(programs.tint.program);
        gl.uniform3fv(programs.tint.color, what.color ?? AREA_COLOR);
        put(programs.tint, mask, q, view);
        gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      }
      if (what.picture && image.full) put(programs.picture, image, q, view);
      if (!area) return;
      gl.useProgram(programs.tint.program);
      gl.uniform1f(programs.tint.tint, what.look === 'tint' ? 1 : 0);
      gl.uniform1f(programs.tint.dim, what.look === 'dim' ? 1 : 0);
      gl.uniform3fv(programs.tint.color, what.color ?? AREA_COLOR);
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
export function AreaMarks({ width, height }: Size) {
  useStore();
  useBoneTool();
  const tool = useAreaTool(), ref = areaRef(), size = { width, height }, s = scene();
  const root = useRef<HTMLDivElement>(null), canvas = useRef<HTMLCanvasElement>(null), by = useRef<Painter>(null);
  const layer = ref?.layer.id ?? '', source = tool.on === 'cut' ? s?.assets.find(a => a.id === ref?.layer.attributes.source) : undefined, pixels = source?.pixels ?? '';
  const clicks = [...(s?.clicks && !ref?.mesh && s.clicks.on === ref?.on && s.clicks.chosen === ref.chosen ? s.clicks.at : []), ...pending()];
  // Painting a mask of the mesh, the brush is the area tool's, and the area is tinted.
  // A mesh's mask is only painted.
  const way = ref?.mesh && tool.way === 'pick' ? 'paint' : tool.way;
  const look: AreaLook | '' = !tool.shown ? '' : tool.on ? tool.view[tool.on] : ref?.mesh ? 'tint' : '';

  useEffect(() => {
    by.current = painter(canvas.current!);
    return () => {
      by.current?.end();
      by.current = null;
    };
  }, []);
  useEffect(() => {
    if (ref) workOn(ref, (a, part, bytes) => by.current?.area(a.width, a.height, part, bytes));
  }, [ref?.on, ref?.chosen, ref?.mesh]);
  useEffect(() => () => workOn(null, null), []);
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
    by.current?.draw(q, v, { picture: !!pixels, area: !!a?.width && !a.empty && sameArea(a, ref), look, color: ref?.mesh === 'still' ? STILL_COLOR : AREA_COLOR });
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

  return (
    <div ref={root} className="area-marks">
      <div className="area-over"><canvas ref={canvas} aria-hidden="true" /></div>
      {way === 'pick' && clicks.map((c, i) => <span key={i} className={cx('area-click', !c.inside && 'less')} />)}
      <div className="area-box" hidden />
      <BrushPen layer={layer} stage={size} label={tr(way === 'pick' ? 'area.pick' : way === 'erase' ? 'area.erase' : 'area.paint')} picks={way === 'pick'} size={tool.size} softness={tool.softness}
        less={() => (way === 'pick' ? turned() || altHeld() : (way === 'erase') !== turned())}
        press={(p, other) => {
          if (!ref) return;
          if (way === 'pick') void pickAt(ref, p, size, !other);
          else dabArea(ref, p, size, (way === 'erase') !== other);
        }} />
    </div>
  );
}
