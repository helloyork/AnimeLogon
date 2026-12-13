// What a track of the timeline moves, as the properties panel has it: whose value it is and what the catalogue says of
// it, for how its numbers are shown and for where its binding is changed.
import type { CatalogAttribute, ProjectScene, SceneLayer } from '../types';
import { t as tr } from '../i18n';
import { isSound } from './binding';
import { boneLabelIn, boneNamed, countOf } from './bonetree';
import { followsData, inputName, trackLabel } from './keyframes';
import { isBodyMotion } from './rig';
import { addedAs, CAMERA, chainsOf, effectInfo, findLayer, scene, SHAPE, shapeHolder, theCatalog, unwritten } from './scene';
import type { Owner } from './scenefields';
import { scaleOf } from './scenewords';
import { addsTo, motionsOf, numbers, weightOf, type Auto } from './sheet';
import type { TrackRef } from './tracks';

// An additive track's weight, as a value of its own: how much of it there is, from nothing to all of it.
const WEIGHT: CatalogAttribute = { name: 'weight', type: 'number', min: 0, max: 1, default: '1', moves: true };
// What stands for the layer where the camera holds it, which nothing of a weight is read from.
const NO_LAYER: SceneLayer = { id: '', kind: 'group', name: '', named: false, attributes: {}, mask: '', effects: [], motions: [] };
function weightOwner(id: string, track: string, s: ProjectScene): { o: Owner; a: CatalogAttribute } | null {
  const layer = findLayer(id.split('/')[0], s)?.layer, motions = motionsOf(s, id), m = motions.find(x => x.id === track);
  return m ? { o: { layer: layer ?? NO_LAYER, of: 'shape', track: { id, property: m.property, track }, bone: { id, name: trackLabel({ id, property: m.property, track }, s), values: m.weight === undefined ? {} : { weight: m.weight }, motions, before: `${track}.` } }, a: WEIGHT } : null;
}
// Null for the camera's, and what the catalogue does not have.
export function ownerOf(ref: TrackRef, s: ProjectScene): { o: Owner; a: CatalogAttribute } | null {
  const weighs = weightOf(ref.property);
  if (weighs && addsTo(s, ref.id, weighs) !== null) return weightOwner(ref.id === CAMERA ? '' : ref.id, weighs, s);
  if (!ref.id || ref.id === CAMERA) return null;
  const slash = ref.id.indexOf('/'), layer = findLayer(slash > 0 ? ref.id.slice(0, slash) : ref.id, s)?.layer, catalog = theCatalog();
  if (!layer || !catalog) return null;
  const dot = ref.property.indexOf('.'), of = dot > 0 ? ref.property.slice(0, dot) : '', name = ref.property.slice(dot + 1);
  if (slash > 0) {
    const bone = layer.bones?.find(b => b.id === ref.id.slice(slash + 1)), own = { id: ref.id, values: bone?.values ?? {}, motions: bone?.motions ?? [], before: '' };
    if (ref.id.startsWith(SHAPE, slash + 1)) {
      const a = catalog.layers.shape?.find(x => x.name === ref.property), shape = shapeHolder(ref.id, s)?.name ?? '';
      return a ? { o: { layer, of: 'shape', bone: { ...own, name: shape } }, a } : null;
    }
    const chains = chainsOf(layer, s), at = boneNamed(chains, ref.id.slice(slash + 1)), chain = at && chains.find(c => c.id === at.chain);
    const label = chain && of === 'sway' && countOf(chain) > 1 ? chain.name : at ? boneLabelIn(chains, at) : ref.id;
    if (of === 'sway') {
      const a = catalog.layers.sway?.find(x => x.name === name), values = Object.fromEntries(Object.entries(own.values).filter(([k]) => k.startsWith('sway.')).map(([k, v]) => [k.slice(5), v]));
      return a ? { o: { layer, of: 'sway', bone: { ...own, name: label, values, before: 'sway.' } }, a } : null;
    }
    const a = catalog.layers.bone?.find(x => x.name === ref.property);
    return a ? { o: { layer, of: 'bone', bone: { ...own, name: label } }, a } : null;
  }
  if (of) {
    const effect = layer.effects.find(e => e.id === of), a = effect && effectInfo(effect.type)?.params.find(x => x.name === name);
    return effect && a ? { o: { layer, effect, of: effect.type }, a } : null;
  }
  const node = catalog.layers.node.find(x => x.name === ref.property);
  if (node) return { o: { layer, of: 'node' }, a: node };
  const own = layer.kind === 'group' ? undefined : catalog.layers[layer.kind]?.find(x => x.name === ref.property);
  return own ? { o: { layer, of: layer.kind }, a: own } : null;
}

// What is written for a value of it, or it is without that; a setting's value where that is what is written.
export const writtenOf = (o: Owner) => o.bone?.values ?? o.effect?.params ?? o.layer.attributes;
export function valueOf(o: Owner, a: CatalogAttribute, s: ProjectScene | null = scene()): string {
  const raw = writtenOf(o)[a.name] ?? unwritten(a, o.bone ? {} : o.layer.attributes);
  return (raw.startsWith('$') ? s?.settings?.find(x => x.id === raw.slice(1))?.default : undefined) ?? raw;
}
// The same of what a track moves, whatever moves it; null where that is not known.
export function writtenValue(ref: TrackRef, s: ProjectScene): string | null {
  if (!ref.id || ref.id === CAMERA) if (!weightOf(ref.property)) return ref.property === 'scale' ? '1' : '0';
  const at = ownerOf(ref, s);
  return at && valueOf(at.o, at.a, s);
}

// How a track's values are shown: what is written times `factor`, with so many digits and that unit.
export function shownOf(ref: TrackRef, s: ProjectScene): { factor: number; digits: number; unit: string } {
  if ((!ref.id || ref.id === CAMERA) && !weightOf(ref.property)) {
    if (ref.property === 'rotation') return { factor: 1, digits: 1, unit: '°' };
    // Where it is, written in pixels of the picture, as a part of the picture.
    if (ref.property === 'x') return { factor: 100 / (s.width || 1920), digits: 2, unit: tr('unit.picture_width') };
    if (ref.property === 'y') return { factor: 100 / (s.height || 1080), digits: 2, unit: tr('unit.picture_height') };
    return { factor: 100, digits: 1, unit: '%' };
  }
  const at = ownerOf(ref, s);
  if (!at) return { factor: 1, digits: 2, unit: '' };
  const { o, a } = at, plain = !o.effect && !o.bone;
  const c = scaleOf(o.of, a, o.effect ? addedAs(o.effect) : o.layer.attributes.preset ?? '', o.layer.attributes.full === 'true' && !findLayer(o.layer.id, s)?.groups.length, plain && o.layer.attributes.space === 'screen');
  return { factor: c.factor, digits: c.digits, unit: c.unit };
}

// What a motion without keys is, in words, for its bar on the timeline: what it follows and the values it comes to, or
// how long it takes and how far it goes.
export function autoText(m: Auto, ref: TrackRef, s: ProjectScene): string {
  // As the fields these are set in round them: a period to tenths, and to tenths too how far the camera and a body go
  // (SceneView.tsx CameraWave, BoneView.tsx BodySection).
  const c = shownOf(ref, s), seconds = (n: number) => `${tr('moves.period')} ${+n.toFixed(1)} ${tr('unit.seconds')}`;
  const tenths = m.kind === 'wave' || m.kind === 'wander' ? !ref.id || ref.id === CAMERA || isBodyMotion(m.motion, ref, s) : false;
  const said = (v: string | undefined) => String(+((+(v ?? 0) || 0) * c.factor).toFixed(tenths ? 1 : c.digits)), unit = c.unit ? (/^[%°]/.test(c.unit) && c.unit.length === 1 ? c.unit : ' ' + c.unit) : '';
  if (m.kind === 'sway') {
    const sway = theCatalog()?.layers.sway, value = (name: string) => {
      const a = sway?.find(x => x.name === name), bone = findLayer(ref.id.slice(0, ref.id.indexOf('/')), s)?.layer.bones?.find(b => b.id === ref.id.slice(ref.id.indexOf('/') + 1));
      return +(bone?.values[`sway.${name}`] ?? (a ? unwritten(a, {}) : 1)) || 1;
    };
    return [tr('bones.sway'), seconds(value('period') / value('swings'))].join(' · ');
  }
  if (m.kind === 'drive' || m.kind === 'keys') {
    // Along a curve, the least and the most of its keys.
    const by = m.motion.by ?? '', keys = (m.motion.keys ?? []).map(k => numbers(k.value, s)[0]);
    return [isSound(by) ? tr('moves.by_sound', { what: inputName(by, s) }) : followsData(inputName(by, s)),
      `${m.kind === 'drive' ? `${said(m.motion.from)} → ${said(m.motion.to)}` : [...new Set([Math.min(...keys), Math.max(...keys)].map(v => said(String(v))))].join(' – ')}${unit}`].join(' · ');
  }
  return [tr(m.kind === 'wave' ? 'moves.by_wave' : 'moves.by_wander'), seconds(+(m.motion.period ?? 1)), `±${said(m.motion.amplitude).replace('-', '')}${unit}`].join(' · ');
}
export const autosText = (autos: Auto[], ref: TrackRef, s: ProjectScene) => autos.map(m => autoText(m, ref, s)).join(' + ');
