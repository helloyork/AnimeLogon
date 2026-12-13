// The closing eyes made of a layer's picture and the lines of its eyes (app/src/eyemaker.h): made and made again, how far
// the stage shows them closed and where they look while they are worked on, and the brush that repairs the skin they are
// covered with. The native side makes the pictures and puts them into the scene (sceneedit::PutEyes); each make is one step.
import { useSyncExternalStore } from 'react';
import { t as tr } from '../i18n';
import { newGesture } from '../preview';
import { toast } from '../store';
import type { SceneEye, SceneEyeLids, SceneLayer } from '../types';
import { followPen, penRadius, sized } from './brush';
import { ask, askEyesReach, askIrises, edit, scene } from './scene';
import { boxOf, inBox, tell, type Size } from './scenepointer';
import type { Point } from './scenesnap';

// `gaze`: the iris is a layer of its own, which looks about, as far as `reach` of the usual way.
export interface EyeStyle { closed: number; thickness: number; curve: number; strands: boolean; gaze: boolean; reach: number }
export const USUAL_STYLE: EyeStyle = { closed: 0.85, thickness: 0.7, curve: 0, strands: true, gaze: false, reach: 1 };
// What each may be, as app/src/projectfolder.h EyeStyle::Fits has it.
export const STYLE_RANGES = { closed: [0, 1.2], thickness: [0.2, 1.5], curve: [-1, 1], reach: [0.2, 1.6] } as const;

/* --- what is shown --- */
// How far the stage shows the eyes closed, or null for as the scene has them. The brush is used on them closed.
let shut: number | null = null;
// Where it shows them looking, across and up, 0 to 1 each, or null for as the scene has them; as the picture does, 0.5,
// while an iris is put in its place.
let look: [number, number] | null = null, straight = false;
// A style not made yet: all of it before the eyes are, then what a slider that is held has.
let trying: { layer: string; style: EyeStyle } | null = null;
let making = false;
export interface RepairBrush {
  on: boolean;
  clone: boolean;      // what lies beside is painted, else the one color there
  size: number;        // its radius as a part of the layer's longer side
  softness: number;
  strength: number;
  from: number[] | null;  // the place in the layer's box it takes from
}
let brush: RepairBrush = { on: false, clone: true, size: 0.005, softness: 0.6, strength: 1, from: null };
export const REPAIR_SIZES = { least: 0.0005, most: 0.05 };
interface Stroke { layer: string; points: number[][]; sent: boolean }
let stroke: Stroke | null = null;

let version = 0;
const listeners = new Set<() => void>();
function changed() {
  version++;
  listeners.forEach(f => f());
  tell();
}
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export const onLids = listen;
export const useLids = () => useSyncExternalStore(listen, () => version);
export const lidsOf = (layer: string): SceneEyeLids | null => scene()?.lids?.[layer] ?? null;
export const styleOf = (layer: string): EyeStyle => {
  const made = lidsOf(layer);
  if (trying?.layer === layer) return trying.style;
  return made ? { closed: made.closed, thickness: made.thickness, curve: made.curve, strands: made.strands, gaze: made.gaze, reach: made.reach } : USUAL_STYLE;
};
export const makingLids = () => making;
export const shutAt = () => (brush.on ? 1 : shut);
export function shutEyes(at: number | null) {
  shut = at;
  changed();
}
export const lookAt = (): [number, number] | null => (straight ? [0.5, 0.5] : look);
export const lookPreview = () => look;
export function lookTo(at: [number, number] | null) {
  look = at;
  changed();
}
export function lookStraight(on: boolean) {
  if (straight === on) return;
  straight = on;
  changed();
}
export const repairBrush = () => brush;
export function setRepairBrush(change: Partial<RepairBrush>) {
  brush = { ...brush, ...change };
  changed();
}
export const sizeRepair = (by: number) => setRepairBrush({ size: sized(brush.size, by, REPAIR_SIZES) });
export const repairStroke = (layer: string) => (stroke?.layer === layer ? stroke : null);
// With another layer or tool nothing is held closed and nothing is painted.
export function leaveLids() {
  if (shut === null && !look && !straight && !brush.on && !trying) return;
  shut = look = trying = null;
  straight = false;
  brush = { ...brush, on: false, from: null };
  changed();
}

// Less high than this, in pixels of the picture, an eye is not taken apart (app/src/eyemaker.h kLeastHeight): measured as
// there, from the middle of the lash line to the lower lid's.
const LEAST = 8;
export function tooSmall(layer: SceneLayer, eyes: SceneEye[]): boolean {
  const picture = scene()?.assets.find(a => a.id === layer.attributes.source);
  return !!picture && eyes.some(e => Math.max(...e.lower.map((p, i) => Math.hypot((p[0] - e.lash[i][0]) * picture.width, (p[1] - e.lash[i][1]) * picture.height))) < LEAST);
}

/* --- steps --- */
export interface Making { style?: Partial<EyeStyle>; whole?: boolean; stroke?: object; clear?: boolean }
export async function makeLids(layer: string, how: Making = {}) {
  if (making) return false;
  making = true;
  changed();
  const a = await ask('projectEyesMake', { layer, gesture: newGesture(), ...how, style: { ...styleOf(layer), ...how.style } });
  making = false;
  trying = null;
  changed();
  if (!a.ok && a.why) toast(a.why);
  return a.ok;
}
// A slider held, and let go of: made anew with it once there are closing eyes, and kept for then before.
export function tryStyle(layer: string, change: Partial<EyeStyle>) {
  trying = { layer, style: { ...styleOf(layer), ...change } };
  changed();
}
export function setStyle(layer: string, change: Partial<EyeStyle> = {}) {
  const made = lidsOf(layer), style = { ...styleOf(layer), ...change };
  if (!made || (Object.keys(style) as (keyof EyeStyle)[]).every(k => style[k] === made[k])) {
    trying = made ? null : { layer, style };
    return changed();
  }
  trying = { layer, style };
  void makeLids(layer);
}
// Whether the eyes look about. What makes them finds the irises; before they are made, they are looked for now, to be
// put right first.
export function setGaze(layer: string, on: boolean) {
  if (!on) look = null;
  setStyle(layer, { gaze: on });
  if (on && !lidsOf(layer)) void findIrises(layer);
}
// The irises of a layer's eyes that have none, in the step with this gesture.
export async function findIrises(layer: string, gesture = newGesture()) {
  if (!scene()?.eyes?.[layer]?.some(e => !e.iris)) return;
  const a = await askIrises(layer);
  if (a.why) return toast(a.why);
  if (a.eyes?.length) await edit([{ do: 'eyesSet', id: layer, eyes: a.eyes }], { gesture });
}

/* --- the brush --- */
// Where it can change anything: the part of the layer's picture round the eyes, and a picture over that, dark where it
// cannot. Asked for anew when the eyes or how they close are others.
let reach: { key: string; layer: string; part: [number, number, number, number]; image: string } | null = null, reachFor = '';
export const repairReach = (layer: string) => (reach?.layer === layer && reach.image ? reach : null);
export function findReach(layer: SceneLayer) {
  const made = lidsOf(layer.id), key = JSON.stringify([layer.id, layer.attributes.source, scene()?.eyes?.[layer.id], made && [made.closed, made.thickness, made.curve]]);
  if (key === reachFor) return;
  reachFor = key;
  void askEyesReach(layer.id).then(a => {
    if (key !== reachFor) return;
    reach = { key, layer: layer.id, part: a.part, image: a.image };
    changed();
  });
}
const sides = (layer: SceneLayer) => {
  const p = scene()?.assets.find(a => a.id === layer.attributes.source);
  return p?.width && p.height ? Math.max(p.width, p.height) / p.width : 1;
};
async function paint(layer: SceneLayer, s: Stroke, from: number[]) {
  s.sent = true;
  changed();
  await makeLids(layer.id, { stroke: { points: s.points, from, clone: brush.clone, radius: +(brush.size * sides(layer)).toFixed(6), softness: brush.softness, strength: brush.strength } });
  if (stroke === s) stroke = null;
  changed();
}
// Alt and a click say where it takes from.
export function pressRepair(layer: SceneLayer, p: Point, size: Size, event: PointerEvent) {
  const first = inBox(layer.id, p, size);
  if (!first || event.button !== 0 || making || stroke) return;
  if (event.altKey) return setRepairBrush({ from: first });
  const from = brush.from;
  if (!from) return void toast(tr('eyes.repair.no_source'));
  const s: Stroke = stroke = { layer: layer.id, points: [first], sent: false }, gap = Math.max(1, penRadius(layer.id, size, brush.size) * 0.2);
  let last = p;
  followPen(p, event, false, to => {
    if (stroke !== s || Math.hypot(to.x - last.x, to.y - last.y) < gap || !boxOf(layer.id, size, true)) return;
    const at = inBox(layer.id, to, size);
    if (at && s.points.length < 4000) s.points.push(at);
    last = to;
    changed();
  }, cancelled => {
    if (stroke !== s) return;
    if (cancelled) {
      stroke = null;
      return changed();
    }
    void paint(layer, s, from);
  });
  changed();
}
// A dab by the keyboard; `other`: the place it takes from.
export function dabRepair(layer: SceneLayer, p: Point, size: Size, other: boolean) {
  const at = inBox(layer.id, p, size);
  if (!at || making || stroke) return;
  if (other) return setRepairBrush({ from: at });
  if (!brush.from) return void toast(tr('eyes.repair.no_source'));
  void paint(layer, stroke = { layer: layer.id, points: [at], sent: false }, brush.from);
}
