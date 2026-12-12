// What a track of the timeline moves, as the properties panel has it: whose value it is and what the catalogue says of
// it, for how its numbers are shown and for where its binding is changed.
import type { CatalogAttribute, ProjectScene } from '../types';
import { t as tr } from '../i18n';
import { isSound } from './binding';
import { boneLabelIn, boneNamed, countOf } from './bonetree';
import { inputName } from './keyframes';
import { addedAs, CAMERA, chainsOf, effectInfo, findLayer, SHAPE, shapeHolder, theCatalog, unwritten } from './scene';
import type { Owner } from './scenefields';
import { scaleOf } from './scenewords';
import type { Auto } from './sheet';
import type { TrackRef } from './tracks';

// Null for the camera's, an additive track's weight, and what the catalogue does not have.
export function ownerOf(ref: TrackRef, s: ProjectScene): { o: Owner; a: CatalogAttribute } | null {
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

// How a track's values are shown: what is written times `factor`, with so many digits and that unit.
export function shownOf(ref: TrackRef, s: ProjectScene): { factor: number; digits: number; unit: string } {
  if (!ref.id || ref.id === CAMERA) {
    if (ref.property === 'rotation') return { factor: 1, digits: 1, unit: '°' };
    // Where it is, written in pixels of the picture, as a part of the picture.
    if (ref.property === 'x') return { factor: 100 / (s.width || 1920), digits: 2, unit: tr('unit.picture_width') };
    if (ref.property === 'y') return { factor: 100 / (s.height || 1080), digits: 2, unit: tr('unit.picture_height') };
    return { factor: 100, digits: 1, unit: '%' };
  }
  const at = ownerOf(ref, s);
  if (!at) {
    // An additive track's weight, from nothing to all of it.
    const dot = ref.property.indexOf('.');
    return dot > 0 && ref.property.slice(dot + 1) === 'weight' ? { factor: 100, digits: 0, unit: '%' } : { factor: 1, digits: 2, unit: '' };
  }
  const { o, a } = at, plain = !o.effect && !o.bone;
  const c = scaleOf(o.of, a, o.effect ? addedAs(o.effect) : o.layer.attributes.preset ?? '', o.layer.attributes.full === 'true' && !findLayer(o.layer.id, s)?.groups.length, plain && o.layer.attributes.space === 'screen');
  return { factor: c.factor, digits: c.digits, unit: c.unit };
}

// What a motion without keys is, in words, for its bar on the timeline: what it follows and the values it comes to, or
// how long it takes and how far it goes.
export function autoText(m: Auto, ref: TrackRef, s: ProjectScene): string {
  const c = shownOf(ref, s), seconds = (n: number) => `${tr('moves.period')} ${+n.toFixed(2)} ${tr('unit.seconds')}`;
  const said = (v: string | undefined) => String(+((+(v ?? 0) || 0) * c.factor).toFixed(c.digits)), unit = c.unit ? (/^[%°]/.test(c.unit) && c.unit.length === 1 ? c.unit : ' ' + c.unit) : '';
  if (m.kind === 'sway') {
    const sway = theCatalog()?.layers.sway, value = (name: string) => {
      const a = sway?.find(x => x.name === name), bone = findLayer(ref.id.slice(0, ref.id.indexOf('/')), s)?.layer.bones?.find(b => b.id === ref.id.slice(ref.id.indexOf('/') + 1));
      return +(bone?.values[`sway.${name}`] ?? (a ? unwritten(a, {}) : 1)) || 1;
    };
    return [tr('bones.sway'), seconds(value('period') / value('swings'))].join(' · ');
  }
  if (m.kind === 'drive') {
    const by = m.motion.by ?? '', what = inputName(by, s);
    return [tr(isSound(by) ? 'moves.by_sound' : 'moves.by_data', { what }), `${said(m.motion.from)} → ${said(m.motion.to)}${unit}`].join(' · ');
  }
  return [tr(m.kind === 'wave' ? 'moves.by_wave' : 'moves.by_wander'), seconds(+(m.motion.period ?? 1)), `±${said(m.motion.amplitude)}${unit}`].join(' · ');
}
export const autosText = (autos: Auto[], ref: TrackRef, s: ProjectScene) => autos.map(m => autoText(m, ref, s)).join(' + ');
