// The physics of a chain of bones in its panel (physics.ts): how it hangs, and how much of it there is. The keys made of it
// follow what is set here, and whatever carries the chain, by themselves; where they do not, because the person has changed
// them, that is said with a button that makes them anew.
import { Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
import { Dismiss16Regular, Link16Regular, People16Regular } from '@fluentui/react-icons';
import { useState } from 'react';
import { list, t as tr, type Key } from '../i18n';
import { useStore } from '../store';
import type { BoneChain, BonePhysics, ProjectScene, SceneLayer } from '../types';
import { Button, cx } from '../ui/controls';
import { holderName, trackLabel } from './keyframes';
import { concealWeight, exposeWeight, HANGS, looseBakes, natureOf, nextNature, physicsBeside, physicsOf, physicsRemove, physicsSet, weighAll, weightOfAll, type Nature } from './physics';
import { PresetPick, useLit } from './PresetPick';
import { beside, boneId, rootOf } from './rig';
import { edit, type Edit, type Values } from './scene';
import { ByUser, range, SceneNumber } from './scenefields';
import type { Scale } from './scenewords';
import { Section, type Sections } from './sections';
import { SWAY } from './sheet';
import { ownerOf } from './trackvalue';

const percent = (most: number) => range(0, most, 100, 0, '%');
const FIELDS: { name: keyof Nature; scale: Scale; plain: number }[] = [
  { name: 'stiffness', scale: percent(1), plain: 0.15 },
  { name: 'air', scale: percent(1), plain: 0.5 },
  { name: 'gravity', scale: percent(2), plain: 1 },
  { name: 'inertia', scale: percent(2), plain: 1 },
  { name: 'wind', scale: percent(1), plain: 0 },
];
const word = (name: keyof Nature) => tr(`physics.${name}` as Key);

export function PhysicsSection({ layer, chain, sections }: { layer: SceneLayer; chain: BoneChain; sections: Sections }) {
  const s = useStore().project?.scene, p = physicsOf(s, layer, chain);
  return (
    <Section value="physics" title={tr('bones.physics')} sections={sections} turn={{ on: !!p, set: on => void edit([on ? physicsSet(layer, chain.id, nextNature(s, layer)) : physicsRemove(layer, chain.id)]) }}>
      {s && p && <PhysicsFields s={s} p={p} layer={layer} chain={chain} />}
    </Section>
  );
}

function PhysicsFields({ s, p, layer, chain }: { s: ProjectScene; p: BonePhysics; layer: SceneLayer; chain: BoneChain }) {
  const id = boneId(layer, chain.id), others = beside(layer, chain), bakes = looseBakes(s, p);
  const put = (values: Partial<Nature>): Edit[] => [physicsSet(layer, chain.id, values)];
  const said = (v: Values) => FIELDS.filter(f => f.name in v).map(f => `${word(f.name)} ${Math.round(Number(v[f.name]) * 100)} %`).join(' · ');
  const names = (of: BonePhysics['loose']) => list(of.map(m => `${holderName(m.id, s)} · ${m.property === SWAY ? tr('bones.sway') : trackLabel(m, s)}`));
  return (
    <>
      {(p.old || p.changed) && (
        <div className="notice bake-note" role="status">
          <span>{tr(p.old ? 'bones.physics.old' : 'bones.physics.changed')}</span>
          <Button size="sm" variant={p.old ? 'primary' : 'secondary'} onClick={() => void edit(put({}))}>{tr('bones.physics.bake')}</Button>
        </div>
      )}
      <div className="props scene-props">
        <PresetPick id={`hang-${id}`} of={{ kind: 'physics', layer, bone: rootOf(chain.id) }} owner={id} presets={HANGS} said={said} has={name => String(natureOf(p)[name as keyof Nature])} edits={v => put(v as Partial<Nature>)} />
        {FIELDS.map(f => <NatureField key={f.name} owner={id} f={f} value={p[f.name]} put={put} />)}
        <WeightField s={s} p={p} id={id} name={chain.name} />
      </div>
      {p.loose.length > 0 && (
        <div className="notice bake-note" role="status">
          <span>{tr('bones.physics.loose', { names: names(p.loose) })}</span>
          {bakes.length > 0 && <Button size="sm" onClick={() => void edit(bakes, { step: tr('step.physics_loose') })}>{tr('bake.title')}</Button>}
        </div>
      )}
      {p.left.length > 0 && <p className="inote">{tr('bones.physics.left', { names: names(p.left) })}</p>}
      {others.length > 0 && <Button size="sm" className="in-section" onClick={() => void physicsBeside(layer, chain, p)}>{tr('bones.physics.beside')}</Button>}
      <Button size="sm" className="in-section" onClick={() => void edit([physicsRemove(layer, chain.id, true)])}>{tr('bones.physics.keep')}</Button>
    </>
  );
}

function NatureField({ owner, f, value, put }: { owner: string; f: (typeof FIELDS)[number]; value: number; put: (v: Partial<Nature>) => Edit[] }) {
  const lit = useLit(owner, f.name);
  return (
    <>
      <span />
      <SceneNumber id={`physics-${f.name}`} label={word(f.name)} detail={tr(`physics.${f.name}.detail` as Key)} value={value} scale={f.scale} lit={lit} modified={value !== f.plain} onReset={() => void edit(put({ [f.name]: f.plain }))} change={v => put({ [f.name]: v })} />
    </>
  );
}

// How much of it there is: the weight of all of its tracks, which whoever uses the theme may be given. Where the tracks have
// weights of their own there is none here.
function WeightField({ s, p, id, name }: { s: ProjectScene; p: BonePhysics; id: string; name: string }) {
  const [open, setOpen] = useState(false), weight = weightOfAll(s, p), label = `${name} · ${tr('bones.physics')}`, first = p.tracks[0];
  if (weight === null) return null;
  const setting = weight.startsWith('$') ? s.settings.find(x => x.id === weight.slice(1)) : undefined, value = +(setting?.default ?? weight);
  const track = first ? ownerOf({ id, property: `${first}.weight` }, s) : null;
  const open_ = tr('moves.open', { name: tr('track.weight') });
  return (
    <>
      <span />
      <SceneNumber id="physics-weight" label={tr('track.weight')} value={value} scale={percent(1)} modified={!setting && value !== 1} onReset={() => void edit(weighAll(s, p, 1))}
        change={v => (setting ? [{ do: 'setting', id: setting.id, default: String(Math.min(v, setting.max ?? v)) }] : weighAll(s, p, v))}
        bind={
          <Popover open={open} onOpenChange={(_, d) => setOpen(d.open)} positioning={{ position: 'before', align: 'top', offset: 8 }} trapFocus>
            <PopoverTrigger disableButtonEnhancement>
              <button type="button" className={cx('bind', setting && 'on')} aria-label={open_} title={setting ? tr('moves.by_user') : open_}>{setting ? <People16Regular /> : <Link16Regular />}</button>
            </PopoverTrigger>
            <PopoverSurface className="pop bind-pop" aria-label={open_}>
              <h3>{tr('track.weight')}</h3>
              <div className="bind-ways" role="radiogroup" aria-label={open_}>
                <button type="button" role="radio" aria-checked={!!setting} className={cx('bind-way', setting && 'on')} onClick={() => { if (!setting) void exposeWeight(s, p, label, weight); }}>
                  <span className="ic"><People16Regular /></span><span className="tx">{tr('moves.user')}</span>
                </button>
                <span className="bind-line" aria-hidden="true" />
                <button type="button" className="bind-way" disabled={!setting} onClick={e => {
                  if (!setting) return;
                  // This button goes dead with it, and Escape is heard only where the focus is.
                  e.currentTarget.parentElement?.querySelector('button')?.focus();
                  void concealWeight(s, p, setting.id, label);
                }}>
                  <span className="ic"><Dismiss16Regular /></span><span className="tx">{tr('moves.fixed')}</span>
                </button>
              </div>
              {setting && track && <ByUser o={track.o} a={track.a} alone />}
            </PopoverSurface>
          </Popover>
        } />
    </>
  );
}
