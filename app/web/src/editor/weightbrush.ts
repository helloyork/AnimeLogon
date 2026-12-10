// The weights of the chain that is selected, and the brush that changes them. The native side has them and does the
// painting (app/src/rigpaint.h); while a stroke is drawn it is asked what would come of it so far, one question
// at a time, and let go the stroke becomes a step. The marks are drawn from here (BoneWeights.tsx).
import type { SceneLayer } from '../types';
import { inBox } from './bonepointer';
import { boneTool, setBoneTool, type Brush } from './bonetool';
import { endAt, endedAt, followPen, penRadius, pressSize, sized } from './brush';
import { bend } from './rig';
import { askWeights, scene, sceneLayer, type Edit } from './scene';
import { boxOf, tell, type Size } from './scenepointer';
import { pointAt, type Point } from './scenesnap';

/* --- what the weights are --- */
export interface Mesh { points: number[]; triangles: number[] }
export interface Weights { layer: string; chain: string; rig: string; mesh: Mesh; values: Uint8Array }
let shown: Weights | null = null;
export const weights = () => shown;

const bytes = (hex: string) => Uint8Array.from({ length: hex.length / 2 }, (_, i) => parseInt(hex.substr(i * 2, 2), 16));
// The file a layer's rig is in, which is another after every edit of its bones; empty for none.
export const rigFileOf = (layer: SceneLayer | undefined) => (layer && scene()?.assets.find(a => a.id === layer.attributes.rig)?.pixels) ?? '';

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
  // Places come in units of the box, and are drawn as parts of it.
  const { width, height, points, triangles } = a.mesh;
  shown = { layer, chain, rig, mesh: { points: points.map((v, i) => v / (i % 2 ? height : width)), triangles }, values: bytes(a.weights) };
  tell();
}

/* --- the brush --- */
export const WEIGHT_SIZES = { least: 0.01, most: 0.3 };
export const sizeBrush = (by: number) => setBoneTool({ size: sized(boneTool().size, by, WEIGHT_SIZES) });
// What the right button does, and Shift with the space bar.
const OPPOSITE: Record<Brush, Brush> = { raise: 'lower', lower: 'raise', smooth: 'smooth' };
const kindOf = (other: boolean) => (other ? OPPOSITE[boneTool().brush] : boneTool().brush);

// Dabs are a part of the radius apart. One pass changes the middle by the strength, whatever the number of dabs that
// is; a press that goes nowhere does as much.
const APART = 0.25, PASS = 4;
interface Stroke { layer: string; chain: string; kind: Brush; points: number[][]; sent: boolean }
let stroke: Stroke | null = null, asking = false, dirty = false;
function weigh(s: Stroke): Edit {
  const t = boneTool(), smooth = s.kind === 'smooth';
  return { do: 'weigh', chain: s.chain, kind: s.kind, points: s.points, radius: t.size, strength: smooth ? t.strength : t.strength / PASS, locked: t.locked.filter(id => id !== s.chain) };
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
  // Made, the project names another file, whose weights the marks ask for (BoneWeights.tsx); refused, or without a
  // change, the file is the same and they are asked for again here.
  if (shown && shown.rig === was && rigFileOf(sceneLayer(s.layer)) === was && (!a.ok || shown.chain === s.chain)) void showWeights(shown.layer, shown.chain, shown.rig);
}
// One dab by the keyboard, or a press that goes nowhere.
export function dab(layer: string, chain: string, p: Point, size: Size, other: boolean) {
  const here = inBox(layer, p, size);
  if (here && !stroke) void put(stroke = { layer, chain, kind: kindOf(other), points: Array.from({ length: PASS }, () => here), sent: false });
}
// With Shift it goes straight on from where the last stroke on the same chain ended.
export function pressWeights(layer: string | undefined, chain: string | undefined, p: Point, size: Size, event: PointerEvent) {
  if (event.altKey) return pressSize(p, event, { size: boneTool().size }, WEIGHT_SIZES, setBoneTool);
  const first = layer && chain ? inBox(layer, p, size) : null, box = layer ? boxOf(layer, size, true) : null;
  if (!layer || !chain || !first || !box || stroke) return;
  const name = `weights ${layer} ${chain}`, before = event.shiftKey ? endedAt(name) : null, other = event.button === 2;
  const s: Stroke = stroke = { layer, chain, kind: kindOf(other), points: [before ?? first], sent: false }, gap = Math.max(1, penRadius(layer, size, boneTool().size) * APART);
  let last = before ? pointAt(box, before[0], before[1]) : p, end = first;
  const go = (to: Point) => {
    const from = last, long = Math.hypot(to.x - from.x, to.y - from.y), n = Math.floor(long / gap);
    end = inBox(layer, to, size) ?? end;
    if (stroke !== s || !n) return;
    for (let i = 1; i <= n; i++) {
      last = { x: from.x + ((to.x - from.x) * gap * i) / long, y: from.y + ((to.y - from.y) * gap * i) / long };
      const place = inBox(layer, last, size);
      if (place) s.points.push(place);
    }
    void preview();
  };
  void preview();
  go(p);
  followPen(p, event, other, go, cancelled => {
    if (stroke !== s) return;
    if (cancelled) {
      stroke = null;
      if (shown) void showWeights(shown.layer, shown.chain, shown.rig);
      return;
    }
    endAt(name, end);
    if (s.points.length === 1) s.points = Array.from({ length: PASS }, () => first);
    void put(s);
  });
}
