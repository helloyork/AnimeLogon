// Keyframe edits of the project's scene, sent (editor/tracks.ts makes them): each call one step to undo, and a drag
// of keys one step however long it lasts. What tracks, keys and clips are called, for undo and for whatever shows them.
import { currentLang, t as tr, type Key } from '../i18n';
import type { ProjectScene, SceneClip } from '../types';
import { boneLabelIn, boneNamed } from './bonetree';
import { CAMERA, chainsOf, edit, findLayer, liveEdits, scene, SHAPE, shapeHolder } from './scene';
import { addedTo, addsTo, SWAY, weightOf } from './sheet';
import * as make from './tracks';
import type { Ease, KeysOf, KeyValue, Shift, TrackRef } from './tracks';
import { effectLabel, layerName, valueName } from './scenewords';

export const setKey = (t: TrackRef, key: KeyValue) => edit([make.keySet(t, key)]);
export const setKeys = (keys: { track: TrackRef; key: KeyValue }[]) => edit(keys.map(k => make.keySet(k.track, k.key)));
export const removeKeys = (keys: KeysOf[]) => edit(keys.map(k => make.keyRemove(k, k.at)));
export const moveKeys = (keys: KeysOf[], s: Shift) => edit([make.keysMove(keys, s)]);
export const easeKeys = (keys: KeysOf[], ease: Ease, bezier?: string) => edit([make.keysEase(keys, ease, bezier)]);
export const putInClip = (t: TrackRef, clip: string, fit = false) => edit([make.trackClip(t, clip, fit)]);
export const addTrack = (id: string, property: string, o?: Parameters<typeof make.trackAdd>[2]) => edit([make.trackAdd(id, property, o)]);
export const setTrack = (t: TrackRef, values: Parameters<typeof make.trackSet>[1]) => edit([make.trackSet(t, values)]);
export const removeTrack = (t: TrackRef) => edit([make.trackRemove(t)]);
export const addClip = (values?: Parameters<typeof make.clipAdd>[0]) => edit([make.clipAdd(values)]);
export const setClip = (clip: string, values: Parameters<typeof make.clipSet>[1], fit = false) => edit([make.clipSet(clip, values, fit)]);
export const removeClip = (clip: string, fit = false) => edit([make.clipRemove(clip, fit)]);
export const setSceneLength = (length: number, fit = false) => edit([make.sceneLength(length, fit)]);
export const bake = (id: string, property: string, how?: make.Baking) => edit([make.bake(id, property, how)]);

// Keys dragged: each `to` moves them from where they were when the drag began, the latest shown as it comes; `end`
// writes the last one, `cancel` puts them back. With `refused`, it is told why a move is not made instead of the person.
export function dragKeys(keys: KeysOf[], refused?: (why: string) => void) {
  const live = liveEdits(refused);
  return {
    to: (s: Shift) => live.step([make.keysMove(keys, s)]),
    end: () => live.end(),
    cancel: () => live.cancel(),
  };
}

/* --- names --- */
const CAMERA_PROPERTIES: Record<string, Key> = { x: 'scene.camera.x', y: 'scene.camera.y', scale: 'scene.camera.scale', rotation: 'scene.camera.rotation' };
// A clip as the person knows it: its name, or "Clip 2" by where it is among them.
export function clipName(clip: SceneClip | string, s: ProjectScene | null = scene()): string {
  const id = typeof clip === 'string' ? clip : clip.id, at = s?.clips.findIndex(c => c.id === id) ?? -1;
  const named = typeof clip === 'string' ? s?.clips[at]?.name : clip.name;
  return named || tr('clip.unnamed', { n: at + 1 || 1 });
}
// An input keys or a clip follow: data by its name, a measure of the sound, the theme's property ("$id") by its label.
const INPUTS: Record<string, Key> = {
  'clock.day': 'moves.data.clock_day', wake: 'moves.data.wake', 'battery.level': 'moves.data.battery_level', 'media.progress': 'moves.data.media_progress', 'date.month': 'moves.data.date_month',
  'audio.level': 'moves.sound.level', 'audio.bass': 'moves.sound.bass', 'audio.mid': 'moves.sound.mid', 'audio.treble': 'moves.sound.treble',
};
export const inputName = (by: string, s: ProjectScene | null = scene()): string =>
  INPUTS[by] ? tr(INPUTS[by]) : s?.settings?.find(x => '$' + x.id === by)?.label ?? by;
// That a value follows this data. Chinese and Japanese set no space round a name of their own characters, and one between
// them and a name's letters or digits.
export function followsData(what: string): string {
  if (currentLang() === 'en') return tr('moves.by_data', { what });
  const latin = /[A-Za-z0-9%)\]]/;
  return tr('moves.by_data', { what: (latin.test(what[0] ?? '') ? ' ' : '') + what + (latin.test(what.at(-1) ?? '') ? ' ' : '') }).trim();
}
// What a track moves, as the fields that set it are labelled: "X" of a layer, "Strength" of its glow, a bone's
// rotation, the camera's zoom; an additive track's weight.
export function propertyName(id: string, property: string, s: ProjectScene | null = scene()): string {
  const weighs = weightOf(property);
  if (weighs && s && addsTo(s, id, weighs) !== null) return tr('track.weight');
  if (!id || id === CAMERA) return CAMERA_PROPERTIES[property] ? tr(CAMERA_PROPERTIES[property]) : property;
  if (property === SWAY) return tr('bones.sway');
  const slash = id.indexOf('/'), layer = findLayer(slash > 0 ? id.slice(0, slash) : id, s)?.layer;
  const dot = property.indexOf('.');
  if (dot > 0) {
    const of = property.slice(0, dot), name = property.slice(dot + 1);
    const effect = layer?.effects.find(e => e.id === of);
    if (effect) return `${effectLabel(layer!, effect)} · ${valueName(effect.type, name)}`;
    if (of === 'sway') return valueName('sway', name);
  }
  if (slash > 0) {
    if (id.startsWith(SHAPE, slash + 1)) return valueName('shape', property);
    // A bone's own words where it has them, else a layer's: its rotation, its place, its scale across or down.
    const own = valueName('bone', property);
    return own !== property ? own : valueName('node', property);
  }
  const kind = layer?.kind === 'group' ? 'node' : layer?.kind ?? 'node', own = valueName(kind, property);
  return own !== property ? own : valueName('node', property);
}
// An additive track as the person knows it: its name, or "Additive 2" by where it is among those of its value.
export function trackName(id: string, track: string, s: ProjectScene | null = scene()): string {
  const named = s?.tracks?.[track]?.name, property = named || !s ? null : addsTo(s, id, track);
  return named || tr('track.unnamed', { n: property === null ? 1 : addedTo(s!, id, property).findIndex(m => m.id === track) + 1 });
}
// What a track is, where nothing over it says more: the value it sets, with the additive track's name where it is one.
export function trackLabel(t: TrackRef, s: ProjectScene | null = scene()): string {
  const of = t.track ?? weightOf(t.property), adds = t.track ? t.property : of && s ? addsTo(s, t.id, of) : null;
  if (!of || adds === null) return propertyName(t.id, t.property, s);
  return [propertyName(t.id, adds, s), trackName(t.id, of, s), ...(t.track ? [] : [tr('track.weight')])].join(' · ');
}
// What holds a track: a layer, a bone, the camera.
export function holderName(id: string, s: ProjectScene | null = scene()): string {
  if (!id || id === CAMERA) return tr('layers.camera');
  const slash = id.indexOf('/'), layer = findLayer(slash > 0 ? id.slice(0, slash) : id, s)?.layer;
  if (!layer) return id;
  if (slash < 0) return layerName(layer);
  const shape = shapeHolder(id, s), chains = chainsOf(layer, s), bone = boneNamed(chains, id.slice(slash + 1));
  return shape?.name ?? (bone ? boneLabelIn(chains, bone) : id.slice(slash + 1));
}
