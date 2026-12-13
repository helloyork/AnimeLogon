// The open project's animated picture as the Editor edits it: its layers, effects and motions, as the native
// side sends them (types.ts ProjectScene), and the edits sent back (app/src/sceneedit.cpp Apply). Nothing
// here knows what an effect is or which values it takes: that is the catalogue's to say.
import { t as tr, tn } from '../i18n';
import { send } from '../native';
import { cancelGesture, newGesture, pv } from '../preview';
import { duringSteps, getState, onProjectAnswer, placeFor, restack, select, setState, stackItem, toast, type Restack } from '../store';
import type { BoneChain, CatalogAttribute, FromNative, ProjectAnswer, ProjectScene, RigShape, SceneCatalog, SceneEffect, SceneLayer, SceneMotion } from '../types';
import { loosened } from './attaching';
import { smoothLoops } from './loops';
import { layerName } from './scenewords';
import { CAMERA, groundIn, layerOfSelection } from './selection';

export type Edit = { do: string } & Record<string, unknown>;
export type Values = Record<string, string | number | boolean | null>;

/* --- what there is --- */
export const scene = (): ProjectScene | null => getState().project?.scene ?? null;

// Where a layer is: the layers it is among, from the bottom up, its place there, and the groups round it,
// the innermost last.
export interface At { layer: SceneLayer; among: SceneLayer[]; index: number; groups: SceneLayer[] }
export function findLayer(id: string | null, s: ProjectScene | null = scene()): At | null {
  const look = (among: SceneLayer[], groups: SceneLayer[]): At | null => {
    for (let index = 0; index < among.length; index++) {
      const layer = among[index];
      if (layer.id === id) return { layer, among, index, groups };
      const in_ = layer.layers && look(layer.layers, [...groups, layer]);
      if (in_) return in_;
    }
    return null;
  };
  return s && id ? look(s.layers, []) : null;
}
export const sceneLayer = (id: string | null) => findLayer(id)?.layer;
// The background is the lowest layer of all while it fills the picture: what the project was made of. Given a
// place of its own it is a layer like the others.
export const groundOf = (s: ProjectScene | null = scene()) => groundIn(s);
export const isGround = (id: string | null) => !!id && groundOf()?.id === id;
// The layer the selection is of: the one selected, or the one whose effect or bones are; the background while its
// row is selected (selection.ts).
export const selectedLayer = (inst: string | null = getState().sel.inst, s: ProjectScene | null = scene()) => layerOfSelection(inst, s);

// Where a particles layer's particles are born, as an area: "<layer>#emit" (app/src/sceneedit.h AreaId).
export const EMIT = '#emit';

// An effect is selected as a part of its layer.
const EFFECT = 'fx:';
export const effectPart = (effect: string) => EFFECT + effect;
export const effectOf = (layer: SceneLayer | undefined, part: string | null): SceneEffect | undefined =>
  part?.startsWith(EFFECT) ? layer?.effects.find(e => e.id === part.slice(EFFECT.length)) : undefined;
// So is a chain of its bones (rig.ts).
const BONE = 'bone:';
export const bonePart = (chain: string) => BONE + chain;
export const chainPart = (part: string | null) => (part?.startsWith(BONE) ? part.slice(BONE.length) : null);
export const chainsOf = (layer: SceneLayer | undefined, s: ProjectScene | null = scene()): BoneChain[] => (layer && s?.rigs?.[layer.attributes.rig]) || [];
export function chainOf(layer: SceneLayer | undefined, part: string | null, s: ProjectScene | null = scene()): BoneChain | undefined {
  const id = chainPart(part);
  return id === null ? undefined : chainsOf(layer, s).find(c => c.id === id);
}
// The shapes of a layer's rig (types.ts RigShape). What weighs one is said of it as of a bone of the layer, "shape:<id>",
// and edits name it "<layer>/shape:<id>" (app/src/sceneedit.cpp Bone); the person's name for it is kept as
// "<rig>/shape:<id>".
export const SHAPE = 'shape:';
export const shapesOf = (layer: SceneLayer | undefined, s: ProjectScene | null = scene()): RigShape[] => (layer && s?.shapes?.[layer.attributes.rig]) || [];
export const shapeOf = (layer: SceneLayer | undefined, id: string | null, s: ProjectScene | null = scene()) => (id === null ? undefined : shapesOf(layer, s).find(x => x.id === id));
// The shape a holder "<layer>/shape:<id>" names, or null for any other.
export function shapeHolder(holder: string, s: ProjectScene | null = scene()): RigShape | null {
  const slash = holder.indexOf('/');
  if (slash < 0 || !holder.startsWith(SHAPE, slash + 1)) return null;
  return shapeOf(findLayer(holder.slice(0, slash), s)?.layer, holder.slice(slash + 1 + SHAPE.length), s) ?? null;
}
// What an effect was added as: its type, or the ready-made one (ready.ts).
export const addedAs = (effect: SceneEffect) => effect.id.replace(/-\d+$/, '');

// What is selected for the camera, whose motions move the picture as a whole.
export { CAMERA };

// Kept and not drawn, whatever its condition says.
export const hidden = (attributes: Record<string, string>) => attributes.hidden === 'true';
export const showing = (on: boolean): Values => ({ hidden: on ? null : true });

// The layers selected, in no order: one, and those beside it.
export function chosen(): string[] {
  const { sel, also } = getState();
  return sel.inst && !sel.part && findLayer(sel.inst) ? [sel.inst, ...also] : [];
}
// Of layers some of which are in others, the outermost.
export const outermost = (ids: string[]) => ids.filter(id => !findLayer(id)?.groups.some(g => ids.includes(g.id)));

// The id the native side gives the next thing of a kind (sceneedit.cpp NewId), so that one batch of edits can
// name what an edit before it makes.
export function nextId(stem: string, s: ProjectScene | null = scene()) {
  let most = 0;
  const see = (id: string) => {
    const m = id.startsWith(stem + '-') ? /^\d+$/.exec(id.slice(stem.length + 1)) : null;
    if (m) most = Math.max(most, +m[0]);
  };
  const walk = (l: SceneLayer) => {
    see(l.id);
    l.effects.forEach(e => see(e.id));
    l.layers?.forEach(walk);
  };
  s?.layers.forEach(walk);
  s?.assets.forEach(a => see(a.id));
  s?.clips.forEach(c => see(c.id));
  return `${stem}-${most + 1}`;
}

/* --- what everything takes --- */
let catalog: SceneCatalog | null = null;
const waiting: (() => void)[] = [];
export const theCatalog = () => catalog;
export function setCatalog(c: SceneCatalog) {
  catalog = c;
  waiting.splice(0).forEach(f => f());
  setState({});
}
export const askCatalog = () => { if (!catalog) send('projectCatalog'); };
export const effectInfo = (type: string) => catalog?.effects.find(e => e.type === type);
export function attributesOf(kind: SceneLayer['kind']): CatalogAttribute[] {
  if (!catalog) return [];
  return [...(kind === 'group' ? [] : catalog.layers[kind]), ...catalog.layers.node];
}
// What an attribute is when it is not written: the particles' preset may say, else the reader's default. What
// particles come to at the end of their life is what they were, unless it is written.
const AT_END: Record<string, string> = { 'size-end': 'size', 'color-end': 'color', 'opacity-end': '' };
export function unwritten(a: CatalogAttribute, attributes: Record<string, string>): string {
  const preset = attributes.preset && catalog?.presets[attributes.preset]?.[a.name], as = AT_END[a.name];
  if (preset || as === undefined) return preset || a.default;
  const first = catalog?.layers.particles.find(x => x.name === as);
  return first ? attributes[as] ?? unwritten(first, attributes) : '1';
}

/* --- motions --- */
// The motions of a layer that move `property`: an attribute, or `<effect>.<parameter>`; with where each is
// among all of the layer's, which is how the native side names them.
export const motionsOf = (motions: SceneMotion[], property: string) =>
  motions.map((motion, at) => ({ motion, at })).filter(m => m.motion.property === property);

// Whether the stage's frames are asked for with a made-up sound where none plays (app/src/host_stage.cpp).
export const stageSound = { sample: false };

/* --- a stroke of a shape, shown before it is made --- */
type Offsets = Extract<FromNative, { type: 'projectOffsets' }>;
const sculpting = new Map<number, (a: Offsets) => void>();
export function setOffsets(a: Offsets) {
  sculpting.get(a.seq)?.(a);
  sculpting.delete(a.seq);
}
// Edits of a layer's shapes (app/src/rigpaint.h EditShapes) shown on the stage, no step; none for the project again.
export function askSculpt(layer: string, edits: Edit[]): Promise<Offsets> {
  const seq = ++pv.seq;
  return new Promise(done => {
    sculpting.set(seq, done);
    send('projectSculpt', { layer, edits, seq });
  });
}

/* --- the eyes in a box over a layer's picture --- */
type EyesFound = Extract<FromNative, { type: 'projectEyes' }>;
const eyeing = new Map<number, (a: EyesFound) => void>();
export function setEyesFound(a: EyesFound) {
  eyeing.get(a.seq)?.(a);
  eyeing.delete(a.seq);
}
// What the finder makes of the box (app/src/eyefinder.h), left, top, right and bottom in parts of the picture: no step.
export function askEyes(layer: string, box: [number, number, number, number]): Promise<EyesFound> {
  const seq = ++pv.seq;
  return new Promise(done => {
    eyeing.set(seq, done);
    send('projectEyes', { layer, box, seq });
  });
}

// The eyes a layer has, each with its iris, looked for where it has none.
export function askIrises(layer: string): Promise<EyesFound> {
  const seq = ++pv.seq;
  return new Promise(done => {
    eyeing.set(seq, done);
    send('projectEyes', { layer, irises: true, seq });
  });
}

// Where the brush that repairs the skin over a layer's eyes can change anything (app/src/eyemaker.h Reach).
type EyesReach = Extract<FromNative, { type: 'projectEyesReach' }>;
const reaching = new Map<number, (a: EyesReach) => void>();
export function setEyesReach(a: EyesReach) {
  reaching.get(a.seq)?.(a);
  reaching.delete(a.seq);
}
export function askEyesReach(layer: string): Promise<EyesReach> {
  const seq = ++pv.seq;
  return new Promise(done => {
    reaching.set(seq, done);
    send('projectEyesReach', { layer, seq });
  });
}

/* --- what can be seen at a point of the stage --- */
const hits = new Map<number, (layers: string[]) => void>();
export function setHit(m: { seq: number; layers: string[] }) {
  hits.get(m.seq)?.(m.layers);
  hits.delete(m.seq);
}
// The layers there, the topmost first; the point in fractions of the stage.
export function askHit(x: number, y: number): Promise<string[]> {
  const seq = ++pv.seq;
  return new Promise(done => {
    hits.set(seq, done);
    send('projectHit', { x, y, seq });
  });
}

// The weights of a chain of a layer's bones, or as they would be after a stroke of the brush.
type Weights = Extract<FromNative, { type: 'projectWeights' }>;
const weighing = new Map<number, (a: Weights) => void>();
export function setWeights(a: Weights) {
  weighing.get(a.seq)?.(a);
  weighing.delete(a.seq);
}
export function askWeights(layer: string, chain: string, mesh: boolean, stroke?: Edit): Promise<Weights> {
  const seq = ++pv.seq;
  return new Promise(done => {
    weighing.set(seq, done);
    send('projectWeights', { layer, chain, mesh, seq, ...(stroke ? { stroke } : {}) });
  });
}

// What is said of the area that is worked on goes to whoever shows it (areapointer.ts).
type Area = Extract<FromNative, { type: 'projectArea' }>;
let heard: (m: Area) => void = () => {};
export const hearArea = (f: (m: Area) => void) => { heard = f; };
export const setArea = (m: Area) => heard(m);

/* --- edits --- */
export function ask(op: string, args: Record<string, unknown>): Promise<ProjectAnswer> {
  const seq = ++pv.seq;
  return new Promise(done => {
    onProjectAnswer(seq, done);
    send(op, { ...args, seq });
  });
}

// Edits made together, which is one step to undo; with a `gesture`, one step with every other edit of it, and
// with `live` not written until one without it. A refusal is said and changes nothing.
// What they make of loops that come round smoothly is kept so, unless that is off (loops.ts). With `fresh`, they are made to
// the scene as it was when the gesture began, whatever the gesture has made of it since.
export async function edit(edits: Edit[], { gesture = 0, live = false, quiet = false, step = '', loops = smoothLoops(), fresh = false } = {}): Promise<ProjectAnswer> {
  const was = scene();
  const a = await ask('projectEdit', { edits, ...(gesture ? { gesture } : {}), ...(live ? { live } : {}), ...(step ? { step } : {}), ...(loops ? { loops } : {}), ...(fresh ? { fresh } : {}) });
  if (a.ok && !edits.some(e => 'attach' in ((e.values as Values | undefined) ?? {}))) sayLoosened(was);
  // Once for all the steps of a gesture.
  if (!a.ok && a.why && !quiet && (!gesture || told !== gesture)) {
    told = gesture;
    toast(a.why);
  }
  return a;
}
let told = 0;

// What a layer was attached to went, or lost its bones: it stays where it was, which is said with undo beside it, after
// `first` where the change says something itself. False when there is nothing to say.
export function sayLoosened(was: ProjectScene | null, first = ''): boolean {
  const gone = loosened(was, scene()), said = gone.length ? tn('attach.loosened', gone.length, { name: layerName(gone[0]) }) : '';
  if (said || first) toast([first, said].filter(Boolean).join(tr('sentence.join')), { label: tr('edit.undo'), op: 'undo' });
  return !!said;
}
// Layers attached to another, "<layer>" for its mesh or "<layer>/<bone>", or to nothing with null: each stays where it is.
export const attachLayers = (ids: string[], to: string | null) => edit(outermost(ids).filter(id => to !== null || findLayer(id)?.layer.attributes.attach).map(id => ({ do: 'set', id, values: { attach: to } })));

// The edits of a gesture: while it lasts the latest is made, the next once that is answered, so that none waits
// in line behind others that are out of date; and the last one is written, or with `cancel` all of them put back. With `refused` it is told why one is,
// or that the latest was not, instead of the person. `step` is what undo calls it, where that is not told from the edits;
// `how` is said of each of them (edit).
export function liveEdits(refused?: (why: string) => void, step = '', how: { loops?: boolean; fresh?: boolean } = {}) {
  const gesture = newGesture();
  let next: Edit[] | null = null, last: Edit[] | null = null, waiting = false, on = false;
  const make = (edits: Edit[], live: boolean) => edit(edits, { ...how, gesture, live, quiet: !!refused, step }).then(a => { refused?.(a.ok ? '' : a.why); return a; });
  const pump = () => {
    if (waiting || !next) return;
    const edits = next;
    next = null;
    waiting = true;
    make(edits, true).then(() => { waiting = false; pump(); });
  };
  return {
    step(edits: Edit[], called = step) {
      if (!on) duringSteps(on = true);
      step = called;
      next = last = edits;
      pump();
    },
    end() {
      const written = last;
      last = next = null;
      if (on) duringSteps(on = false);
      return written ? make(written, false) : null;
    },
    cancel() {
      const begun = !!last;
      last = next = null;
      if (on) duringSteps(on = false);
      if (begun) cancelGesture(gesture);
    },
  };
}

// Edits that need the picture to be animated: it is, in the same step, where it was not yet. `make` is given
// the scene there is then, and may take a while.
export async function change(make: (s: ProjectScene) => Edit[] | Promise<Edit[]>, how: { step?: string; loops?: boolean } = {}): Promise<ProjectAnswer | null> {
  const gesture = newGesture();
  if (!scene()) {
    const a = await ask('projectAnimate', { gesture });
    if (!a.ok) {
      if (a.why) toast(a.why);
      return null;
    }
  }
  const s = scene();
  const a = s && await edit(await make(s), { ...how, gesture });
  return a?.ok ? a : null;
}

/* --- what the list, the menus and the keys do to layers --- */
export const setEffect = (effect: string, values: Values) => edit([{ do: 'effectSet', effect, values }]);
export const showLayers = (ids: string[], on: boolean) => edit(ids.map(id => ({ do: 'set', id, values: showing(on) })));
export function removeLayers(ids: string[]) {
  if (ids.length) edit([{ do: 'remove', ids: outermost(ids) }]);
}
export function removeEffect(effect: string) {
  edit([{ do: 'effectRemove', effect }]);
}
// Copies lie over what they are of, and are selected.
export async function duplicateLayers(ids: string[]) {
  const a = await edit(outermost(ids).map(id => ({ do: 'duplicate', id })));
  if (a.ok) select(a.made[0], null, a.made.slice(1).filter(id => findLayer(id)));
}
export async function groupLayers(ids: string[]) {
  const a = await edit([{ do: 'group', ids: outermost(ids) }]);
  if (a.ok && a.made[0]) select(a.made[0]);
}
export async function ungroupLayer(id: string) {
  const held = findLayer(id)?.layer.layers?.map(l => l.id) ?? [];
  const a = await edit([{ do: 'ungroup', id }]);
  if (a.ok && held.length) select(held[0], null, held.slice(1));
}
// Where `how` takes a layer among those it is with, or null where it would stay: one of the theme's stack among
// the components too, one in a group among what the group holds. Nothing goes under the background.
export function layerPlace(id: string, how: Restack): number | null {
  if (stackItem(id)) return placeFor(id, how);
  const at = findLayer(id);
  if (!at || isGround(id)) return null;
  const least = at.groups.length || !groundOf() ? 0 : 1, most = at.among.length - 1;
  const to = how === 'front' ? most : how === 'back' ? least : at.index + (how === 'forward' ? 1 : -1);
  return to === at.index || to < least || to > most ? null : to;
}
export function restackLayer(id: string, how: Restack) {
  if (stackItem(id)) return restack(id, how);
  const at = findLayer(id), to = layerPlace(id, how);
  // The place is counted with the layer still in it (sceneedit.h Move).
  if (at && to !== null) moveLayers([id], at.groups.at(-1)?.id ?? '', to > at.index ? to + 1 : to);
}
// Into a group or under every other, to a place among the layers there; with `over`, right over that component or
// layer of the theme's stack (layerrows.ts Drop).
export const moveLayers = (ids: string[], parent: string, at: number, over?: string) =>
  edit([{ do: 'move', ids: outermost(ids), ...(over === undefined ? { parent, at } : { over }) }]);

// A picture the person picks, over the other layers.
export async function addPicture() {
  const gesture = newGesture(), fresh = !scene();
  if (fresh && !(await ask('projectAnimate', { gesture })).ok) return null;
  const a = await ask('projectPicture', { gesture, at: -1 });
  // It lies in the middle as large as fits, with a place of its own, to be dragged from there.
  if (a.ok) {
    await edit([{ do: 'drag', ids: a.made, from: [0.5, 0.5], to: [0.5, 0.5], free: true }], { gesture, quiet: true });
    return a.made;
  }
  if (a.why) toast(a.why);
  // None was picked: nothing was done.
  if (fresh) cancelGesture(gesture);
  return null;
}

// Another picture in place of one of the scene's, wherever that is shown.
export async function replacePicture(asset: string) {
  const a = await ask('projectPicture', { gesture: newGesture(), asset });
  if (!a.ok && a.why) toast(a.why);
}

// One more picture the particles layer `layer` wears, which the person picks; made small enough for them there.
export async function wearPicture(layer: string) {
  const a = await ask('projectPicture', { gesture: newGesture(), wear: layer });
  if (!a.ok && a.why) toast(a.why);
}

// Whether the open project's picture can be animated at all: it is, or it is a picture still.
export const canAnimate = () => !!scene() || getState().open?.wallpaper.kind === 'image';
