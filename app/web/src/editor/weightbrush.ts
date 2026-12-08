// The weights of the chain that is selected, and the brush that changes them. The native side has them and does the
// painting (app/src/rigpaint.h); while a stroke is drawn it is asked what would come of it so far, one question
// at a time, and let go the stroke becomes a step. The marks are drawn from here (BoneWeights.tsx).
import { inBox, track } from './bonepointer';
import { boneTool, setBoneTool } from './bonetool';
import { bend } from './rig';
import { askWeights, type Edit } from './scene';
import { boxOf, tell, type Size } from './scenepointer';
import type { Point, Quad } from './scenesnap';

/* --- what the weights are --- */
export interface Mesh { points: number[]; triangles: number[] }
export interface Weights { layer: string; chain: string; rig: string; mesh: Mesh; values: Uint8Array }
let shown: Weights | null = null;
export const weights = () => shown;

const bytes = (hex: string) => Uint8Array.from({ length: hex.length / 2 }, (_, i) => parseInt(hex.substr(i * 2, 2), 16));

// `rig` names the file the weights are in: another one is read again, with its mesh.
let wanted = '';
export async function showWeights(layer: string, chain: string, rig: string) {
  const key = wanted = [layer, chain, rig].join('|');
  if (!layer || !chain || !rig) {
    shown = null;
    return tell();
  }
  const a = await askWeights(layer, chain, true);
  if (wanted !== key || !a.mesh) return;
  shown = { layer, chain, rig, mesh: a.mesh, values: bytes(a.weights) };
  tell();
}

/* --- the brush --- */
// Where it is over the stage, and how large it is there.
let at: Point | null = null;
export const brushAt = () => at;
export function pointBrush(p: Point | null) {
  at = p;
  tell();
}
const side = (q: Quad) => Math.max(Math.hypot(q[1].x - q[0].x, q[1].y - q[0].y), Math.hypot(q[3].x - q[0].x, q[3].y - q[0].y));
export function brushRadius(layer: string, size: Size): number {
  const q = boxOf(layer, size, true);
  return q ? boneTool().size * side(q) : 0;
}
export const sizeBrush = (by: number) => setBoneTool({ size: +Math.min(0.3, Math.max(0.01, boneTool().size * by)).toFixed(3) });

// Dabs are a part of the radius apart. One pass changes the middle by the strength, whatever the number of dabs that
// is; a press that goes nowhere does as much.
const APART = 0.25, PASS = 4;
interface Stroke { layer: string; chain: string; points: number[][]; sent: boolean }
let stroke: Stroke | null = null, asking = false, dirty = false;
function weigh(s: Stroke): Edit {
  const t = boneTool(), smooth = t.brush === 'smooth';
  return { do: 'weigh', chain: s.chain, kind: t.brush, points: s.points, radius: t.size, strength: smooth ? t.strength : t.strength / PASS, locked: t.locked.filter(id => id !== s.chain) };
}
async function preview() {
  dirty = true;
  if (asking) return;
  asking = true;
  while (dirty && stroke && !stroke.sent) {
    dirty = false;
    const s = stroke, a = await askWeights(s.layer, s.chain, false, weigh(s));
    if (stroke !== s || s.sent || !shown || shown.chain !== s.chain) continue;
    shown = { ...shown, values: bytes(a.weights) };
    tell();
  }
  asking = false;
}
async function put(s: Stroke) {
  s.sent = true;
  const was = shown?.rig, a = await bend(s.layer, [weigh(s)]);
  if (stroke === s) stroke = null;
  // Made, the project names another file and its weights are read; refused, or without a change, they are as before.
  if (shown && shown.rig === was && (!a.ok || shown.chain === s.chain)) void showWeights(shown.layer, shown.chain, shown.rig);
}
// One dab by the keyboard, or a press that goes nowhere.
export function dab(layer: string, chain: string, p: Point, size: Size) {
  const here = inBox(layer, p, size);
  if (here && !stroke) void put(stroke = { layer, chain, points: Array.from({ length: PASS }, () => here), sent: false });
}
export function pressWeights(layer: string | undefined, chain: string | undefined, p: Point, size: Size, event: PointerEvent) {
  const first = layer && chain ? inBox(layer, p, size) : null;
  if (!layer || !chain || !first || stroke) return;
  const s: Stroke = stroke = { layer, chain, points: [first], sent: false }, gap = Math.max(1, brushRadius(layer, size) * APART);
  let last = p;
  void preview();
  track(event, by => {
    const to = { x: p.x + by.x, y: p.y + by.y }, n = Math.floor(Math.hypot(to.x - last.x, to.y - last.y) / gap);
    at = to;
    if (stroke !== s || !n) return;
    const from = last, long = Math.hypot(to.x - from.x, to.y - from.y);
    for (let i = 1; i <= n; i++) {
      last = { x: from.x + ((to.x - from.x) * gap * i) / long, y: from.y + ((to.y - from.y) * gap * i) / long };
      const place = inBox(layer, last, size);
      if (place) s.points.push(place);
    }
    void preview();
  }, cancelled => {
    if (stroke !== s) return;
    if (cancelled) {
      stroke = null;
      if (shown) void showWeights(shown.layer, shown.chain, shown.rig);
      return;
    }
    if (s.points.length === 1) s.points = Array.from({ length: PASS }, () => first);
    void put(s);
  });
}
