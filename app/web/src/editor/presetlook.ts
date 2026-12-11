// The thumbnails of presets (PresetRow.tsx): a few strokes on a dark tile, moving as what the preset sets moves on
// the stage - strands swinging, a line waving, water rippling, streaks running, a light glowing. All of them are
// drawn by one loop, some thirty times a second while any is shown; with reduced motion asked for, once, still.
import type { Look } from './presets';

const shown = new Map<HTMLCanvasElement, Look>();
const still = typeof matchMedia === 'function' && matchMedia('(prefers-reduced-motion: reduce)').matches;
let frame = 0, last = 0;

// Draws `look` on `canvas` until the returned function is called; called again, the canvas shows the new look.
export function keepDrawing(canvas: HTMLCanvasElement, look: Look): () => void {
  shown.set(canvas, look);
  // Once it is laid out.
  if (still) requestAnimationFrame(() => draw(canvas, look, 0.6));
  else if (!frame) frame = requestAnimationFrame(tick);
  return () => { shown.delete(canvas); };
}

function tick(now: number) {
  frame = shown.size ? requestAnimationFrame(tick) : 0;
  if (now - last < 32 || document.hidden) return;
  last = now;
  for (const [canvas, look] of shown) draw(canvas, look, now / 1000);
}

const TAU = Math.PI * 2;
const INK = 'rgba(255, 255, 255, 0.86)';
function draw(canvas: HTMLCanvasElement, look: Look, t: number) {
  const ratio = devicePixelRatio || 1, w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h) return;
  if (canvas.width !== Math.round(w * ratio) || canvas.height !== Math.round(h * ratio)) {
    canvas.width = Math.round(w * ratio);
    canvas.height = Math.round(h * ratio);
  }
  const g = canvas.getContext('2d');
  if (!g) return;
  g.setTransform(ratio, 0, 0, ratio, 0, 0);
  g.clearRect(0, 0, w, h);
  g.lineCap = 'round';
  g.lineJoin = 'round';
  g.strokeStyle = INK;
  PAINT[look.kind](g, look as never, t, w, h);
}

const line = (g: CanvasRenderingContext2D, points: [number, number][], width: number, alpha = 1) => {
  g.globalAlpha = alpha;
  g.lineWidth = width;
  g.beginPath();
  points.forEach(([x, y], i) => (i ? g.lineTo(x, y) : g.moveTo(x, y)));
  g.stroke();
  g.globalAlpha = 1;
};
const across = (w: number, step: number, y: (x: number) => number): [number, number][] => {
  const points: [number, number][] = [];
  for (let x = -step; x <= w + step; x += step) points.push([x, y(x)]);
  return points;
};
// Smooth unevenness along a line, from -1 to 1.
const uneven = (x: number) => (Math.sin(x) + 0.6 * Math.sin(2.3 * x + 1.7) + 0.3 * Math.sin(4.1 * x + 0.4)) / 1.9;

const PAINT: { [K in Look['kind']]: (g: CanvasRenderingContext2D, look: Extract<Look, { kind: K }>, t: number, w: number, h: number) => void } = {
  // Three strands hanging from a root, swinging more towards their tips, which lag; the strands a little apart, as
  // strands drawn side by side are.
  swing(g, { reach, seconds }, t, w, h) {
    const top = 5, length = h - 10;
    line(g, [[w * 0.3, top], [w * 0.7, top]], 1.5, 0.45);
    [0.36, 0.5, 0.64].forEach((at, i) => {
      const long = length * [0.86, 1, 0.92][i], points: [number, number][] = [];
      for (let s = 0; s <= 1.0001; s += 1 / 12) points.push([w * at + reach * long * s * s * Math.sin(TAU * (t / seconds - 0.35 * s - i * 0.13)), top + long * s]);
      line(g, points, 2);
    });
  },
  // Lines across, a sine running along them.
  wave(g, { reach, seconds }, t, w, h) {
    for (const at of [0.3, 0.5, 0.7]) line(g, across(w, 2, x => h * at + reach * h * 0.22 * Math.sin(TAU * (x / (w * 0.45) - t / seconds))), 1.5);
  },
  // A horizon, and under it ripples, larger and farther apart the nearer they are.
  water(g, { reach, speed }, t, w, h) {
    const horizon = h * 0.28;
    line(g, [[0, horizon], [w, horizon]], 1, 0.4);
    for (let k = 0; k < 5; k++) {
      const near = (k + 1) / 5, y = horizon + (h - horizon) * near ** 1.3 - 2, size = 5 + 9 * near, high = reach * (0.6 + 2.6 * near);
      line(g, across(w, 1.5, x => y + high * uneven(x / size + t * speed * 1.6 + k * 1.9)), 0.8 + near, 0.35 + 0.55 * near);
    }
  },
  // Streaks running along, wavering as far as the picture is pushed.
  drift(g, { reach, speed }, t, w, h) {
    [0.22, 0.42, 0.62, 0.82].forEach((at, i) => line(g, across(w, 2, x => h * at + reach * 4.5 * uneven(x / 7 - t * speed * 1.1 + i * 2.3)), 1.5, 0.55 + 0.1 * i));
  },
  // A bright point, and the light round it as strong and as wide as the glow is.
  glow(g, { strength, radius }, _t, w, h) {
    const x = w / 2, y = h / 2, r = 4 + radius * 220, light = g.createRadialGradient(x, y, 0, x, y, r);
    light.addColorStop(0, `rgba(255, 244, 222, ${Math.min(1, strength * 1.3)})`);
    light.addColorStop(1, 'rgba(255, 244, 222, 0)');
    g.fillStyle = light;
    g.fillRect(0, 0, w, h);
    g.fillStyle = '#fff';
    g.beginPath();
    g.arc(x, y, 1.6, 0, TAU);
    g.fill();
  },
};
