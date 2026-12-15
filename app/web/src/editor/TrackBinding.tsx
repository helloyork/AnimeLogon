// What moves a value without keys, opened by a press on its bar on the timeline (DopeSheet.tsx, CurveView.tsx): the menu of
// what the value is bound to, as its row in the properties panel opens it; for a chain's sway, how it sways; for an
// additive track along an input, its curve; for the camera, which has no such menu, the curve by which it follows one, or
// how far it goes and how long it takes.
import { Popover, PopoverSurface } from '@fluentui/react-components';
import { useMemo } from 'react';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import type { ProjectScene } from '../types';
import { SwayFields } from './BoneView';
import { followsInput } from './binding';
import { boneNamed } from './bonetree';
import { propertyName, trackLabel } from './keyframes';
import { ResponseCurve } from './ResponseCurve';
import { CAMERA, chainsOf, findLayer, motionsOf } from './scene';
import { BindPanel } from './scenefields';
import { CameraWave } from './SceneView';
import { motionsOf as allOf, SWAY } from './sheet';
import { ownerOf, shownOf } from './trackvalue';
import type { TrackRef } from './tracks';

export interface Opened { ref: TrackRef; x: number; y: number }
export function TrackBinding({ of, onClose }: { of: Opened | null; onClose: () => void }) {
  const s = useStore().project?.scene ?? null;
  const target = useMemo(() => (of ? { getBoundingClientRect: () => new DOMRect(of.x, of.y, 0, 0) } : null), [of]);
  const body = of && s ? bodyOf(of.ref, s, onClose) : null, label = of && s ? tr('moves.open', { name: propertyName(of.ref.id, of.ref.property, s) }) : '';
  return (
    <Popover open={!!body} onOpenChange={(_, d) => { if (!d.open) onClose(); }} positioning={{ target, position: 'above', align: 'start', offset: 8 }} trapFocus>
      <PopoverSurface className="pop bind-pop" aria-label={label}>{body}</PopoverSurface>
    </Popover>
  );
}
// What the format takes for it: the camera's, and of an additive track as much as the value has either way.
function limitsOf(ref: TrackRef, s: ProjectScene): { min: number; max: number } {
  if (!ref.id || ref.id === CAMERA) return ref.property === 'scale' && !ref.track ? { min: 0.1, max: 10 } : { min: -1e5, max: 1e5 };
  const a = ownerOf({ id: ref.id, property: ref.property }, s)?.a, most = (a?.max ?? 1e5) - (a?.min ?? -1e5);
  return { min: Math.max(-1e5, -most), max: Math.min(1e5, most) };
}
function bodyOf(ref: TrackRef, s: ProjectScene, onClose: () => void) {
  const name = propertyName(ref.id, ref.property, s), camera = !ref.id || ref.id === CAMERA;
  if (camera || ref.track) {
    const its = motionsOf(allOf(s, ref.id), ref.property), follows = its.find(m => followsInput(m.motion) && (ref.track ? m.motion.id === ref.track : m.motion.add !== 'true'));
    if (follows) return <><h3>{ref.track ? trackLabel(ref, s) : name}</h3><ResponseCurve of={{ ...follows, id: camera ? '' : ref.id }} shown={{ ...shownOf(ref, s), ...limitsOf(ref, s) }} /></>;
    const waves = ref.track ? [] : its.filter(m => m.motion.kind === 'wave' || m.motion.kind === 'wander');
    return waves.length ? <><h3>{name}</h3>{waves.map(({ motion, at }) => <div key={at} className="props"><CameraWave m={motion} at={at} /></div>)}</> : null;
  }
  if (ref.property === SWAY) {
    const layer = findLayer(ref.id.slice(0, ref.id.indexOf('/')), s)?.layer, chains = chainsOf(layer, s), at = boneNamed(chains, ref.id.slice(ref.id.indexOf('/') + 1)), chain = at && chains.find(c => c.id === at.chain);
    return layer && chain && layer.bones?.find(b => ref.id.endsWith('/' + b.id))?.sways ? <><h3>{name}</h3><SwayFields layer={layer} chain={chain} /></> : null;
  }
  const at = ownerOf(ref, s);
  return at && <BindPanel o={at.o} a={at.a} onClose={onClose} />;
}
