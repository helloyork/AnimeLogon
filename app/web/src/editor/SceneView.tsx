// What the Editor's right column shows of the project's picture: a layer, one of its effects, the camera, and
// of the background what moves it. The values come from the native side's catalogue (scenefields.tsx).
import type { ReactNode } from 'react';
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { MoreHorizontal16Regular, PaintBrush16Regular } from '@fluentui/react-icons';
import { t as tr, type Key } from '../i18n';
import { ORIGIN } from '../native';
import { getState, select, useStore } from '../store';
import type { CatalogAttribute, SceneEffect, SceneLayer, SceneMotion } from '../types';
import { Button, Crumbs, cx, IconButton, Segmented, Switch } from '../ui/controls';
import { AddMotion } from './AddMenu';
import { takeArea } from './areatool';
import { ChoiceField, Prop } from './fields';
import { LayerItems } from './ItemMenu';
import { AREAS, maskSize } from './ready';
import { addedAs, askCatalog, attributesOf, chainPart, chosen, edit, effectInfo, effectPart, groundOf, hidden, removeEffect, removeLayers, replacePicture, scene, sceneLayer, setEffect, theCatalog, type Values } from './scene';
import { removeChain } from './rig';
import { effectIcon } from './sceneicons';
import { range, SceneField, SceneNumber, valueOf, type Owner } from './scenefields';
import { effectLabel, inOrder, layerName, PARTICLE_GROUPS, particlesName } from './scenewords';
import { Section, useSections, type Sections } from './sections';
import { clipSet, runOf } from './tracks';
import { AMOUNTS, strengthAt, strengthsOf, type Strengths } from './strengths';

export function Head({ title, path, menu }: { title: string; path?: { label: string; go?: () => void }[]; menu?: ReactNode }) {
  return (
    <div className="ihead">
      <div className="top">
        {path ? <Crumbs label={tr('inspector.crumbs')} items={[...path, { label: title }]} /> : <h2 className="ititle ellipsis">{title}</h2>}
        {menu && (
          <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" className="more" label={tr('layers.options', { name: title })} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu"><MenuList>{menu}</MenuList></MenuPopover>
          </Menu>
        )}
      </div>
    </div>
  );
}

const Grid = ({ o, list }: { o: Owner; list: CatalogAttribute[] }) => <div className="props scene-props">{list.map(a => <SceneField key={a.name} o={o} a={a} />)}</div>;

/* --- a layer's effects --- */
export function Effects({ layer }: { layer: SceneLayer | undefined }) {
  return (
    <>
      {!!layer?.effects.length && (
        <div className="list fx-list">
          {layer.effects.map(e => {
            const name = effectLabel(layer, e);
            return (
              <div key={e.id} className="item">
                <button type="button" className="go" onClick={() => select(layer.id, effectPart(e.id))}>
                  <span className="ic">{effectIcon(addedAs(e), e.type)}</span>
                  <span className="tx"><span className="ellipsis">{name}</span></span>
                </button>
                <Switch checked={!hidden(e.params)} label={tr('inspector.show_named', { name })} onChange={on => setEffect(e.id, { hidden: on ? null : true })} />
              </div>
            );
          })}
        </div>
      )}
      <AddMotion />
    </>
  );
}

/* --- an effect --- */
// The strengths it is offered in: a row over its values, which it sets together.
export function StrengthRow({ s, has, set, label = tr('scene.preset') }: { s: Strengths; has: (name: string) => string; set: (v: Values) => void; label?: string }) {
  const at = strengthAt(s, has);
  return (
    <>
      <span />
      <Prop label={label}>
        <Segmented label={label} options={s.map(([key], i) => ({ value: String(i), label: tr(key) }))} value={String(at)} onChange={i => set(s[+i][1])} />
      </Prop>
    </>
  );
}

export function EffectView({ layer, effect }: { layer: SceneLayer; effect: SceneEffect }) {
  useStore();
  askCatalog();
  const sections = useSections('effect', ['values', 'area']);
  const o: Owner = { layer, effect, of: effect.type }, info = effectInfo(effect.type), off = hidden(effect.params);
  const byName = new Map(info?.params.map(a => [a.name, a])), strengths = strengthsOf(addedAs(effect), effect.type);
  const free = strengths?.every(([, v]) => Object.keys(v).every(k => !effect.params[k]?.startsWith('$') && !layer.motions.some(m => m.property === `${effect.id}.${k}` && (m.kind === 'drive' || m.kind === 'keys'))));
  return (
    <>
      <Head title={effectLabel(layer, effect)} path={[{ label: layerName(layer), go: () => select(layer.id) }]} menu={
        <>
          <MenuItem onClick={() => setEffect(effect.id, { hidden: off ? null : true })}>{tr(off ? 'layers.show_it' : 'layers.hide_it')}</MenuItem>
          <MenuItem secondaryContent="Delete" onClick={() => removeEffect(effect.id)}>{tr('layers.delete')}</MenuItem>
        </>
      } />
      {info && (
        <Section value="values" title={effectLabel(layer, effect)} sections={sections}>
          <div className="props scene-props">
            {strengths && free && <StrengthRow s={strengths} has={name => valueOf(o, byName.get(name)!)} set={v => setEffect(effect.id, v)} />}
            {inOrder(effect.type, info.params).map(a => <SceneField key={a.name} o={o} a={a} />)}
          </div>
        </Section>
      )}
      <Section value="area" title={tr('scene.area')} sections={sections}><AreaField layer={layer} on={effect.id} mask={effect.mask} clear={() => setEffect(effect.id, { mask: null })} /></Section>
    </>
  );
}

// Where an effect is applied, or a layer is seen: everywhere, in one of the ready-made areas, or as it was painted.
function AreaField({ layer, on, mask, clear }: { layer: SceneLayer; on: string; mask: string; clear: () => void }) {
  const s = scene()!, asset = s.assets.find(a => a.id === mask), now = !asset ? 'all' : asset.area || 'painted';
  const side = asset && ['upper', 'lower', 'left', 'right'].includes(now) ? now : '';
  // While its edge is dragged a smaller mask will do; let go, it is as large as it is painted on.
  const shaped = (edge: number, live?: boolean) => {
    const full = maskSize(layer, s), by = live ? Math.min(1, 640 / Math.max(full.width, full.height)) : 1;
    return [{ do: 'maskAdd', id: on, area: side, edge, width: Math.max(1, Math.round(full.width * by)), height: Math.max(1, Math.round(full.height * by)) }];
  };
  const choices: [string, Key][] = [['all', 'scene.area.all'], ...AREAS.map(a => [a, `scene.area.${a}`] as [string, Key]), ...(now === 'painted' || now === 'whole' ? [[now, `scene.area.${now}`] as [string, Key]] : [])];
  return (
    <>
    <div className="areas" role="radiogroup" aria-label={tr('scene.area')}>
      {choices.map(([area, key]) => (
        <button key={area} type="button" role="radio" aria-checked={now === area} className={cx('area', area)} aria-label={tr(key)} title={tr(key)}
          onClick={() => {
            if (area === now) return;
            if (area === 'all') clear();
            else edit([{ do: 'maskAdd', id: on, area, ...maskSize(layer, s) }]);
          }}>
          {area === 'painted' && asset && <img src={`${ORIGIN}pixels/${asset.pixels}.png`} alt="" draggable={false} />}
        </button>
      ))}
    </div>
    <Button size="sm" className="in-section" icon={<PaintBrush16Regular />} onClick={() => void takeArea('brush')}>{tr('scene.area.paint')}</Button>
    {side && <div className="props area-edge"><SceneNumber id={`edge-${on}`} label={tr('scene.area.edge')} value={asset!.edge ?? 50} scale={range(0, 100, 1, 0, '%')} change={shaped} /></div>}
    </>
  );
}

/* --- a layer --- */
const PLACE = ['x', 'y', 'width', 'height', 'rotation'], ADVANCED = ['scale', 'scale-x', 'scale-y', 'anchor', 'pivot', 'space', 'depth'];
const OWN: Record<SceneLayer['kind'], string[]> = { layer: [], fill: ['color', 'colors', 'gradient'], particles: [], group: [] };

export function SceneLayerView({ layer }: { layer: SceneLayer }) {
  const s = useStore();
  askCatalog();
  const sections = useSections(layer.kind, layer.kind === 'particles' ? ['kind', 'common', 'depth'] : ['effects', 'look', 'place']);
  const all = attributesOf(layer.kind), name = layerName(layer), top = s.project?.scene?.layers.some(l => l.id === layer.id);
  const pick = (names: string[]) => names.map(n => all.find(a => a.name === n)).filter((a): a is CatalogAttribute => !!a);
  const o = (of: string): Owner => ({ layer, of });
  const several = chosen().length;
  if (several > 1) {
    return (
      <>
        <Head title={tr('layers.several', { n: several })} menu={<LayerItems id={layer.id} />} />
        <Section value="look" title={tr('scene.look')} sections={sections}><Together /></Section>
      </>
    );
  }
  // What fills the box it is in has no place of its own until it is given one.
  const fills = layer.attributes.full === 'true' || ((layer.kind === 'fill' || layer.kind === 'particles') && !(layer.attributes.width && layer.attributes.height));
  const own = OWN[layer.kind].filter(n => n !== 'gradient' || layer.attributes.colors);
  const free = () => edit([{ do: 'drag', ids: [layer.id], from: [0.5, 0.5], to: [0.5, 0.5], free: true }]);
  return (
    <>
      <Head title={name} menu={<LayerItems id={layer.id} />} />
      {layer.kind === 'particles' ? <Particles layer={layer} sections={sections} /> : (
        <Section value="effects" title={tr('scene.effects')} sections={sections}><Effects layer={layer} /></Section>
      )}
      <Section value="look" title={tr('scene.look')} sections={sections}>
        <Grid o={o(layer.kind)} list={pick(own)} />
        <Grid o={o('node')} list={pick(['opacity', 'blend'])} />
        {layer.kind === 'layer' && <Button size="sm" className="in-section" onClick={() => replacePicture(layer.attributes.source)}>{tr('scene.replace_picture')}</Button>}
      </Section>
      <Section value="place" title={tr('scene.place')} sections={sections}>
        {fills ? <Button size="sm" onClick={free}>{tr('scene.free')}</Button> : (
          <>
            {/* A group without a size is as large as what it holds. */}
            <Grid o={o('node')} list={pick(PLACE.filter(n => layer.kind !== 'group' || !['width', 'height'].includes(n) || layer.attributes[n]))} />
            {layer.kind !== 'group' && <Button size="sm" className="in-section" onClick={() => fill(layer)}>{tr('scene.fill_stage')}</Button>}
          </>
        )}
      </Section>
      {layer.kind === 'particles' && <Section value="effects" title={tr('scene.effects')} sections={sections}><Effects layer={layer} /></Section>}
      <Section value="area" title={tr('scene.area')} sections={sections}>
        <AreaField layer={layer} on={layer.id} mask={layer.mask} clear={() => edit([{ do: 'set', id: layer.id, values: { mask: null } }])} />
      </Section>
      <Section value="advanced" title={tr('scene.advanced')} sections={sections}>
        {layer.kind === 'particles' && <Grid o={o('particles')} list={pick(['max', 'seed'])} />}
        <Grid o={o('node')} list={pick(ADVANCED.filter(n => (!fills || !['anchor', 'space'].includes(n)) && (top || !['space', 'depth'].includes(n))))} />
      </Section>
    </>
  );
}
// It covers what it is in again: a fill and particles by having no size, a picture by filling.
const fill = (l: SceneLayer) => edit([{ do: 'set', id: l.id, values: { x: null, y: null, width: null, height: null, anchor: null, rotation: null, ...(l.kind === 'layer' ? { full: true } : {}) } }]);

// Several layers at once: what they all have.
function Together() {
  const ids = chosen(), opacity = attributesOf('group').find(a => a.name === 'opacity'), s = scene();
  const first = s && opacity ? +valueOf({ layer: s.layers.find(l => l.id === ids[0]) ?? s.layers[0], of: 'node' }, opacity) : 1;
  return (
    <div className="props scene-props">
      <span />
      <SceneNumber id="together-opacity" label={tr('param.node.opacity')} value={first} scale={range(0, 1, 100, 0, '%')} change={v => ids.map(id => ({ do: 'set', id, values: { opacity: v } }))} />
    </div>
  );
}

function Particles({ layer, sections }: { layer: SceneLayer; sections: Sections }) {
  const all = attributesOf('particles'), o: Owner = { layer, of: 'particles' }, preset = layer.attributes.preset ?? '', amounts = AMOUNTS[preset];
  const rate = all.find(a => a.name === 'rate');
  const set = (values: Values) => edit([{ do: 'set', id: layer.id, values }]);
  // Another kind is that kind as it comes: what was changed of the one before was for it.
  const change = (to: string) => {
    const values: Values = { preset: to, source: null };
    for (const a of all) if (a.name !== 'preset' && a.name !== 'source' && layer.attributes[a.name] !== undefined) values[a.name] = null;
    if (layer.attributes.blend !== undefined) values.blend = null;
    set(values);
  };
  return (
    <>
      {PARTICLE_GROUPS.map(([value, title, names]) => (
        <Section key={value} value={value} title={tr(title)} sections={sections}>
          <div className="props scene-props">
            {value === 'common' && preset && (
              <><span /><ChoiceField id="particles-kind" label={tr('scene.kind')} value={preset} modified={false} onReset={() => {}} options={Object.keys(theCatalog()?.presets ?? {}).map(p => ({ value: p, label: particlesName(p) }))} write={change} /></>
            )}
            {value === 'common' && amounts && rate && <StrengthRow s={amounts} has={() => valueOf(o, rate)} set={set} />}
            {names.map(n => all.find(a => a.name === n)).map(a => a && <SceneField key={a.name} o={o} a={a} />)}
          </div>
        </Section>
      ))}
    </>
  );
}

/* --- the camera --- */
const CAMERA_NAMES: Record<string, Key> = { x: 'scene.camera.x', y: 'scene.camera.y', scale: 'scene.camera.scale', rotation: 'scene.camera.rotation' };
export function CameraView() {
  const s = useStore(), now = s.project!.scene!, sections = useSections('camera', ['scale', 'x', 'y', 'rotation']);
  const set = (at: number, motion: SceneMotion, values: object) => [{ do: 'motionSet', id: '', at, motion: { ...motion, ...values } }];
  const seconds = range(1, 60, 1, 1, tr('unit.seconds'), { min: 0.5, max: 600 }), zoom = range(1, 1.5, 100, 1, '%', { min: 0.1, max: 10, bend: 2 }), shift = (unit: Key) => range(0, 0.1, 100, 1, tr(unit), { max: 1, bend: 2 }), turn = range(0, 10, 1, 1, '°', { max: 180 });
  return (
    <>
      <Head title={tr('layers.camera')} menu={<MenuItem secondaryContent="Delete" onClick={removeCamera}>{tr('layers.delete')}</MenuItem>} />
      {now.camera.motions.map((m, at) => {
        // Keys run over their own duration, their clip's length or the main timeline's: a change of it is of that
        // run, the keys spread over it as they lay over the old one.
        const name = tr(CAMERA_NAMES[m.property] ?? 'layers.camera'), id = `camera-${at}`, side = m.property === 'x' ? now.width : now.height, keys = m.keys, run = runOf(m, now);
        return (
          <Section key={id} value={m.property} title={name} sections={sections}>
            <div className="props">
              {m.kind === 'keys' && keys && keys.length > 1 && (
                <>
                  <SceneNumber id={id + '-from'} label={tr('scene.camera.from')} value={+keys[0].value} scale={zoom} change={v => set(at, m, { keys: keys.map((k, i) => (i ? k : { ...k, value: v })) })} />
                  <SceneNumber id={id + '-to'} label={tr('scene.camera.to')} value={+keys[keys.length - 1].value} scale={zoom} change={v => set(at, m, { keys: keys.map((k, i) => (i < keys.length - 1 ? k : { ...k, value: v })) })} />
                  {'seconds' in run && (
                    <SceneNumber id={id + '-time'} label={tr('inspector.duration')} value={run.seconds} scale={seconds}
                      change={v => (m.clip ? [clipSet(m.clip, { length: v }, true)] : set(at, m, { duration: v, keys: keys.map(k => ({ ...k, at: +((+k.at / run.seconds) * v).toFixed(4) })) }))} />
                  )}
                </>
              )}
              {(m.kind === 'wander' || m.kind === 'wave') && (
                <>
                  <SceneNumber id={id + '-amplitude'} label={tr('moves.amplitude')} value={m.property === 'rotation' ? +(m.amplitude ?? 0) : +(m.amplitude ?? 0) / side} scale={m.property === 'rotation' ? turn : shift(m.property === 'x' ? 'unit.picture_width' : 'unit.picture_height')}
                    change={v => set(at, m, { amplitude: m.property === 'rotation' ? v : +(v * side).toFixed(2) })} />
                  <SceneNumber id={id + '-period'} label={tr('moves.period')} value={+(m.period ?? 1)} scale={seconds} change={v => set(at, m, { period: v })} />
                </>
              )}
            </div>
          </Section>
        );
      })}
    </>
  );
}
export function removeCamera() {
  const n = scene()?.camera.motions.length ?? 0;
  if (n) edit(Array.from({ length: n }, (_, i) => ({ do: 'motionRemove', id: '', at: n - 1 - i })));
}

/* --- the background --- */
// Over the wallpaper's own fields: what moves it. Under them, what lets go of it.
export function GroundEffects({ sections }: { sections: Sections }) {
  useStore();
  return <Section value="effects" title={tr('scene.effects')} sections={sections}><Effects layer={groundOf()} /></Section>;
}
export function FreeGround() {
  const ground = groundOf();
  if (!ground) return null;
  return (
    <Button size="sm" className="in-section" onClick={async () => {
      const a = await edit([{ do: 'drag', ids: [ground.id], from: [0.5, 0.5], to: [0.5, 0.5], free: true }]);
      if (a.ok) select(ground.id);
    }}>{tr('scene.free')}</Button>
  );
}

// Delete, for what is selected of the picture; false when nothing of it is.
export function removeSelected(part: string | null): boolean {
  const ids = chosen(), layer = sceneLayer(getState().sel.inst), chain = chainPart(part);
  if (part?.startsWith('fx:')) removeEffect(part.slice(3));
  else if (layer && chain) void removeChain(layer, chain);
  else if (ids.length) removeLayers(ids);
  else return false;
  return true;
}
