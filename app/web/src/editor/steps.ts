// What each change the Editor's page sends is called ("Add “Petals”"), as undo and redo say what they take back
// (app/src/projects.h Gesture). Named from what the message asks, with the project as it is before it is done, in
// the page's language; a message that changes nothing is called nothing.
import { t as tr, type Key } from '../i18n';
import { nameSteps } from '../native';
import { getState } from '../store';
import type { SceneEffect, SceneLayer } from '../types';
import { CAMERA, chainsOf, EMIT, findLayer, scene } from './scene';
import { effectLabel, effectName, layerName, particlesName } from './scenewords';

type Args = Record<string, unknown>;
const said = (key: Key, name: string) => tr(key, { name });
const str = (v: unknown) => (typeof v === 'string' ? v : '');

// A layer, an effect, a bone or the camera, by the id an edit names it by.
function effectBy(id: string): { layer: SceneLayer; effect: SceneEffect } | null {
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
function nameOf(id: string): string {
  if (!id || id === CAMERA) return tr('layers.camera');
  // Where a particles layer's particles are born is that layer's (areatool.ts EMIT).
  if (id.endsWith(EMIT)) return nameOf(id.slice(0, -EMIT.length));
  const slash = id.indexOf('/');
  if (slash > 0) {
    const layer = findLayer(id.slice(0, slash))?.layer, chain = id.slice(slash + 1).replace(/-\d+$/, '');
    return chainsOf(layer).find(c => c.id === chain)?.name ?? (layer ? layerName(layer) : id);
  }
  const layer = findLayer(id)?.layer;
  if (layer) return layerName(layer);
  const fx = effectBy(id);
  if (fx) return effectLabel(fx.layer, fx.effect);
  return getState().open?.instances.find(i => i.id === id)?.label ?? id;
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
    case 'rename': return said('step.rename', nameOf(id));
    case 'set': case 'effectSet': case 'boneSet': {
      const of = e.do === 'effectSet' ? str(e.effect) : id;
      if (keys.length === 1 && keys[0] === 'hidden') return said(values.hidden ? 'step.hide' : 'step.show', nameOf(of));
      if (keys.length && keys.every(k => k === 'x' || k === 'y')) return said('step.move', nameOf(of));
      if (keys.length && keys.every(k => k === 'width' || k === 'height')) return said('step.size', nameOf(of));
      if (keys.length === 1 && keys[0] === 'rotation') return said('step.turn', nameOf(of));
      if (keys.length === 1 && keys[0] === 'mask') return said('step.area', nameOf(of));
      return said('step.change', nameOf(of));
    }
    case 'effectAdd': return said('step.add', str(e.as) && str(e.as) !== str(e.type) ? tr(('ready.' + str(e.as)) as Key) : effectName(str(e.type)));
    case 'effectRemove': return said('step.remove', nameOf(str(e.effect)));
    case 'effectMove': return said('step.order', nameOf(str(e.effect)));
    case 'motionAdd':
      // The camera's slow moves are added as several of them at once.
      if (!id && all.every(x => x.do === 'motionAdd' && !x.id)) return said('step.add', tr('ready.camera'));
      return said('step.change', nameOf(id));
    case 'motionSet': case 'motionRemove': return said('step.change', nameOf(id));
    case 'maskAdd': return said('step.area', nameOf(id));
    case 'drag': return many(e.ids, 'step.move', 'step.move');
    case 'size': return said('step.size', nameOf(id));
    case 'turn': return said('step.turn', nameOf(id));
    case 'wear': case 'lifeSet': return said('step.change', nameOf(id));
    case 'setting': return said('step.change', nameOf(str(e.on) || id));
    // A setting taken away is named as it was shown to whoever uses the theme.
    case 'settingRemove': return said('step.change', scene()?.settings?.find(x => x.id === id)?.label || nameOf(id));
  }
  return '';
}

// A change of a layer's bones (app/src/rigedit.cpp Make).
function boneName(layer: string, e: Args): string {
  const chain = chainsOf(findLayer(layer)?.layer).find(c => c.id === str(e.chain));
  switch (e.do) {
    case 'draw': return tr('step.bones');
    case 'remove': return said('step.remove', chainsOf(findLayer(layer)?.layer).find(c => c.id === str((e.chains as unknown[])?.[0]))?.name ?? '');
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
    case 'projectPicture': return tr(a.asset ? 'step.replace' : 'step.picture');
    case 'projectBrush': case 'projectPick': case 'projectShape':
      return a.chosen ? tr('step.selection') : said('step.area', nameOf(str(a.on)));
    case 'projectCut': return tr('area.cut');
    case 'projectRig': {
      const edits = (a.edits as Args[] | undefined) ?? [];
      return edits[0] ? boneName(str(a.layer), edits[0]) : '';
    }
    case 'set': case 'setMany': case 'clear': case 'importFont': case 'importPicture': case 'importSound':
      return inst === 'wallpaper' ? tr('step.background') : said('step.change', nameOf(inst));
    case 'visible': return said(a.on ? 'step.show' : 'step.hide', nameOf(inst));
    case 'removeInstance': return said('step.remove', nameOf(inst));
    case 'add': return said('step.add', getState().lib?.components.find(c => c.id === str(a.component))?.name ?? str(a.component));
    case 'move': return said('step.order', nameOf(str(a.item)));
    case 'wallpaper': case 'fit': case 'blur': case 'brightness': case 'focus': case 'stillReset': case 'stillTake':
      return tr('step.background');
    case 'addPart': case 'removePart': return tr('step.background');
    case 'music': case 'musicVolume': case 'musicCrossfade': case 'musicReset': case 'greeting': case 'greetingVolume': case 'greetingSounds':
    case 'greetingReset': case 'greetingAdd': case 'crossfade': case 'wake': case 'wakeSeconds': case 'interactive':
      return tr('step.theme');
  }
  return '';
}

nameSteps(stepOf);
