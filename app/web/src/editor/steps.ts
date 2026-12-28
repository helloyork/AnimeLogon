// What each change the Editor's page sends is called ("Add “Petals”"), as undo and redo say what they take back
// (app/src/projects.h Gesture). Named from what the message asks, with the project as it is before it is done, in
// the page's language; a message that changes nothing is called nothing.
import { t as tr, tn, type Key } from '../i18n';
import { nameSteps } from '../native';
import { getState } from '../store';
import type { SceneEffect, SceneLayer, SceneMotion } from '../types';
import { followsInput } from './binding';
import { boneLabel, boneLabelIn, boneNamed, countOf } from './bonetree';
import { CAMERA, chainsOf, EMIT, findLayer, scene, SHAPE, shapeHolder, shapeOf } from './scene';
import { clipName, trackLabel, trackName } from './keyframes';
import { effectLabel, effectName, layerName, particlesName } from './scenewords';
import { keyNear, trackOf, tracksOf } from './tracks';

type Args = Record<string, unknown>;
const said = (key: Key, name: string) => tr(key, { name });
const str = (v: unknown) => (typeof v === 'string' ? v : '');

// A layer, an effect, a bone or the camera, by the id an edit names it by.
export function effectBy(id: string): { layer: SceneLayer; effect: SceneEffect } | null {
  const walk = (list: SceneLayer[]): { layer: SceneLayer; effect: SceneEffect } | null => {
    for (const layer of list) {
      const effect = layer.effects.find(e => e.id === id);
      if (effect) return { layer, effect };
      const inner = layer.layers && walk(layer.layers);
      if (inner) return inner;
    }
    return null;
  };
  return walk(scene()?.layers ?? []);
}
// A mask is changed; where particles are born is a change of them.
const areaStep = (on: string): Key => (on.endsWith(EMIT) ? 'step.change' : 'step.area');
// `property` is what is changed of a bone, where that is said: how it sways is its whole chain's.
function nameOf(id: string, property = ''): string {
  if (!id || id === CAMERA) return tr('layers.camera');
  // Where a particles layer's particles are born is that layer's (areatool.ts EMIT).
  if (id.endsWith(EMIT)) return nameOf(id.slice(0, -EMIT.length));
  const slash = id.indexOf('/');
  const shape = shapeHolder(id);
  if (shape) return shape.name;
  // A chain or a shape of a rig, as a rename names it: "<rig>/<chain>", "<rig>/shape:<id>".
  const rig = slash > 0 ? id.slice(0, slash) : '', part = id.slice(slash + 1), s = scene();
  const ofRig = part.startsWith(SHAPE) ? s?.shapes?.[rig]?.find(x => x.id === part.slice(SHAPE.length)) : s?.rigs?.[rig]?.find(c => c.id === part);
  if (ofRig) return ofRig.name;
  if (slash > 0) {
    // A bone of a rig as a rename names it, "<rig>/bone:<bone>", or one of a layer's.
    const ofRig = s?.rigs?.[rig], layer = findLayer(rig)?.layer, chains = ofRig ?? chainsOf(layer), bone = boneNamed(chains, part.replace(/^bone:/, ''));
    if (bone) return property.startsWith('sway') ? chains.find(c => c.id === bone.chain)!.name : boneLabelIn(chains, bone);
    return layer ? layerName(layer) : id;
  }
  const layer = findLayer(id)?.layer;
  if (layer) return layerName(layer);
  if (scene()?.clips.some(c => c.id === id)) return clipName(id);
  const fx = effectBy(id);
  if (fx) return effectLabel(fx.layer, fx.effect);
  return getState().open?.instances.find(i => i.id === id)?.label ?? id;
}
// What a motion moves: an effect's value is the effect's, as exposing it to the theme's user is (`setting`'s `on`),
// though the motion is kept on its layer; anything else is the layer's or the bone's that keeps it.
function moverName(id: string, at: unknown, motion: unknown): string {
  let property = str((motion as Args | undefined)?.property);
  if (!property && typeof at === 'number') {
    const layer = findLayer(id)?.layer;
    property = layer?.motions[at]?.property ?? '';
  }
  const dot = property.indexOf('.'), layer = dot > 0 && !id.includes('/') ? findLayer(id)?.layer : undefined;
  const effect = layer?.effects.find(x => x.id === property.slice(0, dot));
  return layer && effect ? effectLabel(layer, effect) : nameOf(id, property);
}
// An additive track by its id alone, as a rename and muting name it.
function trackCalled(track: string): string {
  const s = scene(), found = s && tracksOf(s).find(t => t.ref.track === track);
  return found ? trackName(found.ref.id, track) : '';
}
const settingName = (id: string) => scene()?.settings?.find(x => x.id === id)?.label || id;
// Keys: of a track, "the X of Sea"; several, counted.
const what = (e: Args) => ({ name: nameOf(str(e.id), str(e.property)), what: trackLabel({ id: str(e.id) || CAMERA, property: str(e.property), track: str(e.track) || undefined }) });
const ats = (v: unknown) => (Array.isArray(v) ? v.length : v === undefined ? 0 : 1);
const counted = (keys: unknown) => (Array.isArray(keys) ? keys.reduce((n: number, k) => n + ats((k as Args)?.at), 0) : 0);
function keysSet(all: Args[]): string {
  const sets = all.filter(e => e.do === 'keySet'), s = scene();
  const isNew = (e: Args) => {
    const t = s && trackOf(s, { id: str(e.id), property: str(e.property), track: str(e.track) || undefined });
    return !t || keyNear(t.motion, +(e.at as number)) < 0;
  };
  const added = sets.some(isNew);
  // A property's first key in the clip that is open is made in several steps (keying.ts firstKey).
  if (all.some(e => e.do === 'trackClip')) return tr('step.key_add', what(sets[0]));
  if (sets.length === 1) return tr(added ? 'step.key_add' : 'step.key_change', what(sets[0]));
  return tn(added ? 'step.keys_add' : 'step.keys_change', sets.length);
}
const many = (ids: unknown, one: Key, several: Key) => {
  const list = Array.isArray(ids) ? ids.map(str) : [];
  return list.length > 1 ? tr(several, { n: list.length }) : said(one, nameOf(list[0] ?? ''));
};

// One edit of the scene (app/src/sceneedit.cpp Apply).
function editName(e: Args, all: Args[]): string {
  const id = str(e.id), values = (e.values ?? {}) as Record<string, unknown>, keys = Object.keys(values);
  switch (e.do) {
    case 'add':
      if (e.kind === 'particles') return said('step.add', particlesName(str(e.preset)));
      if (e.kind === 'group') return tr('layers.group');
      return said('step.add', tr('add.fill'));
    case 'remove': return many(e.ids, 'step.remove', 'step.remove_many');
    case 'duplicate': return all.length > 1 ? tr('step.duplicate_many', { n: all.length }) : said('step.duplicate', nameOf(id));
    case 'move': return many(e.ids, 'step.order', 'step.order');
    case 'group': return tr('layers.group');
    case 'ungroup': return tr('layers.ungroup');
    case 'rename': return said('step.rename', trackCalled(id) || nameOf(id));
    case 'set': case 'effectSet': case 'boneSet': {
      const of = e.do === 'effectSet' ? str(e.effect) : id;
      if (e.do === 'boneSet' && keys.some(k => k.startsWith('sway'))) return said('step.change', nameOf(of, 'sway'));
      if (keys.length === 1 && keys[0] === 'hidden') return said(values.hidden ? 'step.hide' : 'step.show', nameOf(of));
      if (keys.length && keys.every(k => k === 'x' || k === 'y')) return said('step.move', nameOf(of));
      if (keys.length && keys.every(k => k === 'width' || k === 'height')) return said('step.size', nameOf(of));
      if (keys.length === 1 && keys[0] === 'rotation') return said('step.turn', nameOf(of));
      if (keys.length === 1 && keys[0] === 'mask') return said('step.area', nameOf(of));
      if (e.do === 'set' && keys.length === 1 && keys[0] === 'attach') return said(values.attach ? 'step.attach' : 'step.detach', nameOf(of));
      return said('step.change', nameOf(of));
    }
    case 'effectAdd': return said('step.add', str(e.as) && str(e.as) !== str(e.type) ? tr(('ready.' + str(e.as)) as Key) : effectName(str(e.type)));
    case 'effectRemove': return said('step.remove', nameOf(str(e.effect)));
    case 'effectMove': return said('step.order', nameOf(str(e.effect)));
    case 'motionAdd':
      // The camera's slow moves are added as several of them at once.
      if (!id && all.every(x => x.do === 'motionAdd' && !x.id)) return said('step.add', tr('ready.camera'));
      return said('step.change', moverName(id, e.at, e.motion));
    case 'motionSet': {
      // The curve a value follows an input by, whatever of it changed.
      const m = e.motion as SceneMotion;
      if (followsInput(m)) return said('step.response', trackLabel({ id, property: m.property, ...(m.add === 'true' ? { track: m.id } : {}) }));
      return said('step.change', moverName(id, e.at, e.motion));
    }
    case 'motionRemove': return said('step.change', moverName(id, e.at, e.motion));
    case 'maskAdd': return said(areaStep(id), nameOf(id));
    case 'eyesSet': return said('step.eyes', nameOf(id));
    case 'meshSet': {
      const locked = (e.values as Args | undefined)?.locked;
      return said(locked === undefined ? 'step.mesh' : locked ? 'step.mesh_lock' : 'step.mesh_unlock', nameOf(id));
    }
    case 'drag': return many(e.ids, 'step.move', 'step.move');
    case 'size': return said('step.size', nameOf(id));
    case 'turn': return said('step.turn', nameOf(id));
    case 'wear': case 'lifeSet': return said('step.change', nameOf(id));
    // A setting is named as it is shown to whoever uses the theme; one made for a value, by what has the value.
    case 'setting':
      if (str(e.on)) return said('step.change', nameOf(str(e.on)));
      return id ? said('step.change', settingName(id)) : said('step.add', str(e.label));
    case 'settingRemove': return said('step.remove', settingName(id));
    case 'settingMove': return said('step.order', settingName(id));
    case 'settingPlace': case 'settingUnplace': return said('step.change', settingName(id));
    case 'settingGroup': return !str(e.label) ? said('step.add', str(e.to)) : str(e.to) && str(e.to) !== str(e.label) ? said('step.rename', str(e.label)) : said('step.change', str(e.label));
    case 'settingGroupRemove': return said('step.remove', str(e.label));
    case 'settingGroupMove': return said('step.order', str(e.label));
    case 'keySet': return keysSet(all);
    case 'keyRemove': return tn('step.keys_remove', all.filter(x => x.do === 'keyRemove').reduce((n, x) => n + ats(x.at), 0));
    case 'keysMove': return tn('step.keys_move', all.reduce((n, x) => n + (x.do === 'keysMove' ? counted(x.keys) : 0), 0));
    case 'keysEase': return tn('step.keys_ease', counted(e.keys));
    case 'trackClip': return str(e.clip) ? tr('step.track_clip', { ...what(e), clip: clipName(str(e.clip)) }) : tr('step.track_main', what(e));
    case 'trackAdd': return tr('step.track_add', what(e));
    case 'trackSet': return tr('step.track_weight', what(e));
    case 'trackMute': return said(e.muted ? 'step.track_mute' : 'step.track_unmute', trackCalled(str((e.tracks as unknown[] | undefined)?.[0])));
    case 'trackRemove': return tr('step.track_remove', what(e));
    case 'clipAdd': return tr('step.clip_add');
    case 'clipSet': return said('step.clip_set', clipName(str(e.clip)));
    case 'clipRemove': return said('step.clip_remove', clipName(str(e.clip)));
    case 'sceneLength': return tr('step.length');
    case 'sceneStill': return tr('step.still');
    case 'bake': return tr('step.bake', what(e));
    case 'physicsSet': return said(!scene()?.physics?.[id] ? 'step.physics_on' : keys.length ? 'step.physics' : 'step.physics_bake', nameOf(id, 'sway'));
    case 'physicsRemove': return said(e.keep ? 'step.physics_keep' : 'step.physics_off', nameOf(id, 'sway'));
  }
  return '';
}

// A change of a layer's bones (app/src/rigedit.cpp Make), or of the shapes of its rig (app/src/rigpaint.h EditShapes).
function boneName(layer: string, e: Args): string {
  const chains = chainsOf(findLayer(layer)?.layer), chain = chains.find(c => c.id === str(e.chain));
  const bone = () => (chain ? boneLabel(chain, Math.min(+(e.at ?? 0), countOf(chain) - 1)) : nameOf(layer));
  const shape = shapeOf(findLayer(layer)?.layer, str(e.shape))?.name ?? '';
  switch (e.do) {
    case 'shapeAdd': return tr('step.shape_add');
    case 'shapeDuplicate': return said('step.duplicate', shape);
    case 'shapeRemove': return said('step.remove', shape);
    case 'shapeReset': return said('step.shape_reset', shape);
    case 'shapeMirror': return said('step.shape_mirror', shape);
    case 'sculpt': case 'shapeDrag': return said('step.shape', shape);
    case 'draw': return tr('step.bones');
    case 'remove': return said('step.remove', chainsOf(findLayer(layer)?.layer).find(c => c.id === str((e.chains as unknown[])?.[0]))?.name ?? '');
    case 'drop': return said('step.remove', bone());
    case 'parent': return said('step.change', e.at ? bone() : chain?.name ?? nameOf(layer));
    case 'joint': return tr('step.joint');
    case 'split': return tr('bones.split');
    case 'join': return tr('bones.join');
    case 'weigh': case 'unpaint': return tr('step.weights');
  }
  return said('step.change', chain?.name ?? nameOf(layer));
}

// What a message does to the project or its theme; empty for one that asks or shows something.
export function stepOf(op: string, a: Args): string {
  if (!getState().project) return '';
  const inst = str(a.instance);
  switch (op) {
    case 'projectEdit': {
      const edits = (a.edits as Args[] | undefined) ?? [];
      const first = edits.find(e => e.do !== 'maskAdd' && e.do !== 'maskFill') ?? edits[0];
      return first ? editName(first, edits) : '';
    }
    case 'projectEyesMake': {
      const of = str(a.layer), name = nameOf(of);
      return said(a.stroke ? 'step.eyes_repair' : a.clear ? 'step.eyes_repair_clear' : getState().project?.scene?.lids?.[of] ? 'step.eyes_remake' : 'step.eyes_make', name);
    }
    case 'projectPicture': return tr(a.asset ? 'step.replace' : 'step.picture');
    case 'projectBrush': case 'projectPick': case 'projectShape':
      return a.chosen ? tr('step.selection') : said(a.mesh ? 'step.mesh' : areaStep(str(a.on)), nameOf(str(a.on)));
    case 'projectCut': return tr('area.cut');
    case 'projectRig': {
      const edits = (a.edits as Args[] | undefined) ?? [];
      return edits[0] ? boneName(str(a.layer), edits[0]) : '';
    }
    case 'set': case 'setMany': case 'clear': case 'importFont': case 'importPicture': case 'importSound':
      if (inst === 'wallpaper') return tr('step.background');
      // Where a component is, and that alone, as the arrow keys and a drag on the stage set it: moved, as a layer is.
      return said(op !== 'clear' && placing(op === 'set' ? [str(a.key)] : Object.keys((a.values as Args | undefined) ?? {})) ? 'step.move' : 'step.change', nameOf(inst));
    case 'visible': return said(a.on ? 'step.show' : 'step.hide', nameOf(inst));
    case 'removeInstance': return said('step.remove', nameOf(inst));
    case 'add': return said('step.add', getState().lib?.components.find(c => c.id === str(a.component))?.name ?? str(a.component));
    case 'move': return said('step.order', nameOf(str(a.item)));
    case 'wallpaper': case 'fit': case 'blur': case 'brightness': case 'focus': case 'stillReset': case 'stillTake':
      return tr('step.background');
    case 'addPart': case 'removePart': return tr('step.background');
    case 'music': case 'musicVolume': case 'musicCrossfade': case 'musicReset': case 'greeting': case 'greetingVolume': case 'greetingSounds':
    case 'greetingReset': case 'greetingAdd': case 'crossfade': case 'material': case 'wake': case 'wakeSeconds': case 'interactive':
      return tr('step.theme');
  }
  return '';
}

// Whether a component's values are only where one of its panels is: its offsets, the anchor they are from, and
// whether it is pinned to that.
export const placing = (keys: string[]) => keys.some(k => /\.offset-[xy]$/.test(k)) && keys.every(k => /\.(offset-[xy]|anchor|pin)$/.test(k));

nameSteps(stepOf);
