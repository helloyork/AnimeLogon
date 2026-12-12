// What the Editor's right column shows of the project's picture: a layer - its transform, what it shows, the stack
// of its effects - the camera, and of the background its effects. The values come from the native side's catalogue
// (scenefields.tsx).
import { useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, ChevronDown12Regular, ChevronRight12Regular, Dismiss16Regular, Eye16Regular, EyeOff16Regular, MoreHorizontal16Regular, PaintBrush16Regular, ReOrderDotsVertical16Regular } from '@fluentui/react-icons';
import { t as tr, type Key } from '../i18n';
import { ORIGIN } from '../native';
import { getState, select, useStore } from '../store';
import type { CatalogAttribute, SceneEffect, SceneLayer, SceneLifeKey, SceneMotion } from '../types';
import { Button, Crumbs, cx, IconButton, NumberInput } from '../ui/controls';
import { AddMotion } from './AddMenu';
import { takeArea } from './areatool';
import { ChoiceField, ColorField, Prop, ToggleField } from './fields';
import { LayerItems } from './ItemMenu';
import { AREAS, maskSize } from './ready';
import { addedAs, askCatalog, attributesOf, chainPart, chosen, edit, effectInfo, effectOf, effectPart, EMIT, groundOf, hidden, removeEffect, removeLayers, replacePicture, scene, sceneLayer, setEffect, theCatalog, wearPicture, type Values } from './scene';
import { dropEffectAt } from './effectstack';
import { removeChain } from './rig';
import { effectIcon } from './sceneicons';
import { PresetPick } from './PresetPick';
import { range, saidValue, SceneField, SceneNumber, valueOf, type Owner } from './scenefields';
import { effectLabel, inOrder, layerName, PARTICLE_GROUPS, particlesName, valueName, wordName } from './scenewords';
import { Section, useSections, type Sections } from './sections';
import { ShapeWeights } from './ShapeView';
import { presetsOf } from './strengths';
import { clipSet, runOf } from './tracks';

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
// The stack of a layer's effects, in the order they are applied, each a card that unfolds to all of its values
// and its mask. A card pressed selects its effect, which the stage then marks; dragged by its handle, it goes
// elsewhere in the stack. Under them, what adds another.

// Which cards are unfolded, by effect, for as long as the window is open. A card unfolds when its effect is
// selected, and stays so until it is folded.
const unfolded = new Set<string>();

export function EffectStack({ layer }: { layer: SceneLayer | undefined }) {
  const s = useStore();
  askCatalog();
  const [, setTurns] = useState(0);
  const stack = useRef<HTMLDivElement>(null);
  const [line, setLine] = useState<number | null>(null);
  const [lifted, setLifted] = useState('');
  const on = layer && s.sel.inst === layer.id ? effectOf(layer, s.sel.part)?.id : undefined;
  const opened = useRef<string | undefined>(undefined);
  if (on !== opened.current) {
    opened.current = on;
    if (on) unfolded.add(on);
  }
  const effects = layer?.effects ?? [];
  const fold = (id: string, open: boolean) => {
    if (open) unfolded.add(id);
    else unfolded.delete(id);
    setTurns(n => n + 1);
  };
  // Dragged by its handle: a line where it would go, which it goes to once let go.
  const grab = (e: ReactPointerEvent<HTMLElement>, from: number, effect: string) => {
    if (e.button !== 0 || !stack.current) return;
    e.preventDefault();
    e.stopPropagation();
    const box = stack.current, handle = e.currentTarget, y0 = e.clientY;
    const cards = () => [...box.querySelectorAll<HTMLElement>(':scope > .fx-card')];
    let to: ReturnType<typeof dropEffectAt> = null, moving = false;
    handle.setPointerCapture(e.pointerId);
    const move = (ev: PointerEvent) => {
      if (!moving && Math.abs(ev.clientY - y0) < 4) return;
      moving = true;
      setLifted(effect);
      const all = cards();
      to = dropEffectAt(all.map(c => { const r = c.getBoundingClientRect(); return r.top + r.height / 2; }), from, ev.clientY);
      const at = to && (all[to.line] ? all[to.line].offsetTop - 5 : all[all.length - 1].offsetTop + all[all.length - 1].offsetHeight + 3);
      setLine(at);
    };
    const end = (ev: PointerEvent) => {
      handle.removeEventListener('pointermove', move);
      handle.removeEventListener('pointerup', end);
      handle.removeEventListener('pointercancel', end);
      setLine(null);
      setLifted('');
      if (ev.type === 'pointerup' && moving && to) void edit([{ do: 'effectMove', effect, at: to.at }]);
    };
    handle.addEventListener('pointermove', move);
    handle.addEventListener('pointerup', end);
    handle.addEventListener('pointercancel', end);
  };
  return (
    <div className="fx">
      <h3 className="fx-head">{tr('scene.effects.n', { n: effects.length })}</h3>
      {layer && effects.length > 0 && (
        <div ref={stack} className={cx('fx-stack', lifted && 'moving')} role="list" aria-label={tr('scene.effects')}>
          {effects.map((e, i) => (
            <EffectCard key={e.id} layer={layer} effect={e} at={i} count={effects.length} on={on === e.id} open={unfolded.has(e.id)} lifted={lifted === e.id}
              fold={open => fold(e.id, open)} grab={ev => grab(ev, i, e.id)} />
          ))}
          {line !== null && <span className="drop-line" style={{ top: line, left: 0 }} aria-hidden="true" />}
        </div>
      )}
      <AddMotion />
    </div>
  );
}

function EffectCard({ layer, effect, at, count, on, open, lifted, fold, grab }: {
  layer: SceneLayer;
  effect: SceneEffect;
  at: number;
  count: number;
  on: boolean;
  open: boolean;
  lifted: boolean;
  fold: (open: boolean) => void;
  grab: (e: ReactPointerEvent<HTMLElement>) => void;
}) {
  const name = effectLabel(layer, effect), off = hidden(effect.params);
  const [naming, setNaming] = useState(false);
  const card = useRef<HTMLDivElement>(null);
  const pick = () => select(layer.id, effectPart(effect.id));
  // Selected elsewhere, on the stage or by adding it, it is brought into sight.
  const seen = useRef(on);
  if (on !== seen.current) {
    seen.current = on;
    if (on) requestAnimationFrame(() => card.current?.scrollIntoView({ block: 'nearest' }));
  }
  const press = () => {
    if (!on) {
      pick();
      if (!open) fold(true);
    } else fold(!open);
  };
  const move = (to: number) => edit([{ do: 'effectMove', effect: effect.id, at: to }]);
  const key = (e: ReactKeyboardEvent<HTMLElement>) => {
    if (e.key === 'Delete') removeEffect(effect.id);
    else if (e.key === 'F2') setNaming(true);
    else return;
    e.preventDefault();
    e.stopPropagation();
  };
  return (
    <div ref={card} role="listitem" className={cx('fx-card', on && 'on', open && 'open', off && 'off', lifted && 'lifted')} aria-label={name}>
      {/* The second press of a double click, which names it, leaves it as the first left it. */}
      <div className="fx-h" onClick={e => { if (e.detail < 2) press(); }}>
        <span className="fx-grip" title={tr('scene.effect.drag')} aria-hidden="true" onPointerDown={grab} onClick={e => e.stopPropagation()}><ReOrderDotsVertical16Regular /></span>
        <span className="ic">{effectIcon(addedAs(effect), effect.type)}</span>
        {naming ? (
          <EffectName effect={effect.id} name={name} done={() => setNaming(false)} />
        ) : (
          <button type="button" className="fx-name" aria-expanded={open} aria-current={on || undefined} onKeyDown={key}
            onClick={e => { e.stopPropagation(); if (e.detail < 2) press(); }} onDoubleClick={e => { e.stopPropagation(); setNaming(true); }}>
            <span className="ellipsis">{name}</span>
            {name !== effect.type && <small className="fx-type">{effect.type}</small>}
          </button>
        )}
        <span className="fx-acts" onClick={e => e.stopPropagation()}>
          <IconButton size="sm" quiet className="eye" role="switch" aria-checked={!off} label={tr('inspector.show_named', { name })} tip={tr(off ? 'layers.show' : 'layers.hide', { name })}
            icon={off ? <EyeOff16Regular /> : <Eye16Regular />} onClick={() => setEffect(effect.id, { hidden: off ? null : true })} />
          <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" quiet className="more" label={tr('layers.options', { name })} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu">
              <MenuList>
                <MenuItem onClick={() => setEffect(effect.id, { hidden: off ? null : true })}>{tr(off ? 'layers.show_it' : 'layers.hide_it')}</MenuItem>
                <MenuItem secondaryContent="F2" onClick={() => setNaming(true)}>{tr('layers.rename')}</MenuItem>
                <MenuDivider />
                <MenuItem disabled={at === 0} onClick={() => move(at - 1)}>{tr('scene.effect.up')}</MenuItem>
                <MenuItem disabled={at === count - 1} onClick={() => move(at + 1)}>{tr('scene.effect.down')}</MenuItem>
                <MenuDivider />
                <MenuItem secondaryContent="Delete" onClick={() => removeEffect(effect.id)}>{tr('layers.delete')}</MenuItem>
              </MenuList>
            </MenuPopover>
          </Menu>
          <IconButton size="sm" quiet className="fx-fold" aria-expanded={open} label={tr(open ? 'layers.fold' : 'layers.unfold', { name })}
            icon={open ? <ChevronDown12Regular /> : <ChevronRight12Regular />} onClick={() => fold(!open)} />
        </span>
      </div>
      {/* A press anywhere in it selects its effect first: the mask it paints is the selected effect's. */}
      {open && <div className="fx-b" onPointerDownCapture={() => { if (!on) pick(); }}><EffectFields layer={layer} effect={effect} /></div>}
    </div>
  );
}

// Its name, typed in its card. An empty one gives it back the name of what it is.
function EffectName({ effect, name, done }: { effect: string; name: string; done: () => void }) {
  const [text, setText] = useState(name);
  const over = useRef(false);
  const end = (keep: boolean) => {
    if (over.current) return;
    over.current = true;
    if (keep && text.trim() !== name) void edit([{ do: 'rename', id: effect, name: text.trim() }]);
    done();
  };
  return (
    <input className="name-box" autoFocus value={text} maxLength={64} spellCheck={false} aria-label={tr('layers.name')} onFocus={e => e.currentTarget.select()}
      onChange={e => setText(e.currentTarget.value)} onBlur={() => end(true)} onClick={e => e.stopPropagation()}
      onKeyDown={e => {
        e.stopPropagation();
        if (e.nativeEvent.isComposing) return;
        if (e.key === 'Enter') end(true);
        if (e.key === 'Escape') end(false);
      }} />
  );
}

// All of an effect's values, under the presets it is offered in, and its mask.
function EffectFields({ layer, effect }: { layer: SceneLayer; effect: SceneEffect }) {
  const o: Owner = { layer, effect, of: effect.type }, info = effectInfo(effect.type);
  const byName = new Map(info?.params.map(a => [a.name, a])), presets = presetsOf(addedAs(effect), effect.type);
  // What a preset sets is free to be set: no sound, data, key frames or setting has it.
  const free = presets?.every(([, v]) => Object.keys(v).every(k => byName.has(k) && !effect.params[k]?.startsWith('$') && !layer.motions.some(m => m.property === `${effect.id}.${k}` && (m.kind === 'drive' || m.kind === 'keys'))));
  const said = (v: Values) => Object.entries(v).map(([k, x]) => `${valueName(effect.type, k)} ${saidValue(o, byName.get(k)!, Number(x))}`).join(' · ');
  return (
    <>
      {info && (
        <div className="props scene-props">
          {presets && free && <PresetPick id={`preset-${effect.id}`} owner={effect.id} presets={presets} has={name => valueOf(o, byName.get(name)!)} said={said}
            edits={v => [{ do: 'effectSet', effect: effect.id, values: v }]} />}
          {inOrder(effect.type, info.params).map(a => <SceneField key={a.name} o={o} a={a} />)}
        </div>
      )}
      <div className="fx-mask">
        <h4 className="pgroup">{tr('scene.area')}</h4>
        <AreaField layer={layer} on={effect.id} mask={effect.mask} clear={() => setEffect(effect.id, { mask: null })} />
      </div>
    </>
  );
}

// Where an effect is applied, or a layer is seen: everywhere, in one of the ready-made areas, or as it was painted.
function AreaField({ layer, on, mask, clear }: { layer: SceneLayer; on: string; mask: string; clear: () => void }) {
  // Where particles are born is painted with the same brush, on that area rather than the layer's mask.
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
    <Button size="sm" className="in-section" icon={<PaintBrush16Regular />} onClick={() => void takeArea('brush', on)}>{tr('scene.area.paint')}</Button>
    {side && <div className="props area-edge"><SceneNumber id={`edge-${on}`} label={tr('scene.area.edge')} value={asset!.edge ?? 50} scale={range(0, 100, 1, 0, '%')} change={shaped} /></div>}
    </>
  );
}

/* --- a layer --- */
// Its transform first: where it is, how large and turned, how opaque, how it is blended. Then what it shows, then its
// effects, its own mask, and what is seldom changed.
const PLACE = ['x', 'y', 'width', 'height', 'rotation'], ADVANCED = ['scale-x', 'scale-y', 'anchor', 'pivot', 'space', 'depth'];
const OWN: Record<SceneLayer['kind'], string[]> = { layer: [], fill: ['color', 'colors', 'gradient'], particles: [], group: [] };

export function SceneLayerView({ layer }: { layer: SceneLayer }) {
  const s = useStore();
  askCatalog();
  const sections = useSections(layer.kind, layer.kind === 'particles' ? ['transform', 'kind', 'common', 'pictures', 'depth'] : ['transform', 'content']);
  const all = attributesOf(layer.kind), name = layerName(layer), top = s.project?.scene?.layers.some(l => l.id === layer.id);
  const pick = (names: string[]) => names.map(n => all.find(a => a.name === n)).filter((a): a is CatalogAttribute => !!a);
  const o = (of: string): Owner => ({ layer, of });
  const several = chosen().length;
  if (several > 1) {
    return (
      <>
        <Head title={tr('layers.several', { n: several })} menu={<LayerItems id={layer.id} />} />
        <Section value="transform" title={tr('scene.transform')} sections={sections}><Together /></Section>
      </>
    );
  }
  // What fills the box it is in has no place of its own until it is given one.
  const fills = layer.attributes.full === 'true' || ((layer.kind === 'fill' || layer.kind === 'particles') && !(layer.attributes.width && layer.attributes.height));
  const own = OWN[layer.kind].filter(n => n !== 'gradient' || layer.attributes.colors);
  const free = () => edit([{ do: 'drag', ids: [layer.id], from: [0.5, 0.5], to: [0.5, 0.5], free: true }]);
  // A group without a size is as large as what it holds.
  const place = fills ? [] : PLACE.filter(n => layer.kind !== 'group' || !['width', 'height'].includes(n) || layer.attributes[n]);
  return (
    <>
      <Head title={name} menu={<LayerItems id={layer.id} />} />
      <Section value="transform" title={tr('scene.transform')} sections={sections}>
        <Grid o={o('node')} list={pick([...place, 'scale', 'opacity', 'blend'])} />
        {fills ? <Button size="sm" className="in-section" onClick={free}>{tr('scene.free')}</Button>
          : layer.kind !== 'group' && <Button size="sm" className="in-section" onClick={() => fill(layer)}>{tr('scene.fill_stage')}</Button>}
      </Section>
      {layer.kind === 'layer' && (
        <Section value="content" title={tr('scene.picture')} sections={sections}>
          <Button size="sm" onClick={() => replacePicture(layer.attributes.source)}>{tr('scene.replace_picture')}</Button>
        </Section>
      )}
      {layer.kind === 'layer' && <ShapeWeights layer={layer} sections={sections} />}
      {layer.kind === 'fill' && <Section value="content" title={tr('scene.fill')} sections={sections}><Grid o={o('fill')} list={pick(own)} /></Section>}
      {layer.kind === 'particles' && <Particles layer={layer} sections={sections} />}
      <EffectStack layer={layer} />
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
  const all = attributesOf('particles'), preset = layer.attributes.preset ?? '';
  const set = (values: Values) => edit([{ do: 'set', id: layer.id, values }]);
  // Another kind is that kind as it comes: what was changed of the one before was for it.
  const change = (to: string) => {
    const values: Values = { preset: to, source: null };
    for (const a of all) if (a.name !== 'preset' && a.name !== 'source' && layer.attributes[a.name] !== undefined) values[a.name] = null;
    if (layer.attributes.blend !== undefined) values.blend = null;
    set(values);
  };
  // A curve over their lives takes the place of what they come to at the end.
  const curved = (n: string) => n.endsWith('-end') && !!layer.life?.[n.slice(0, -4)]?.length;
  const emit = all.find(a => a.name === 'emit'), born = layer.attributes.emit === 'mask';
  return (
    <>
      {PARTICLE_GROUPS.map(([value, title, names]) => (
        <Section key={value} value={value} title={tr(title)} sections={sections}>
          <div className="props scene-props">
            {value === 'common' && preset && (
              <><span /><ChoiceField id="particles-kind" label={tr('scene.kind')} value={preset} modified={false} onReset={() => {}} options={Object.keys(theCatalog()?.presets ?? {}).map(p => ({ value: p, label: particlesName(p) }))} write={change} /></>
            )}
            {names.filter(n => !curved(n)).map(n => all.find(a => a.name === n)).map(a => a && (a.name === 'emit' ? <Born key={a.name} layer={layer} a={a} /> : <SceneField key={a.name} o={{ layer, of: 'particles' }} a={a} />))}
          </div>
          {value === 'motion' && emit && born && (
            <div className="fx-mask">
              <h4 className="pgroup">{tr('scene.born')}</h4>
              <AreaField layer={layer} on={layer.id + EMIT} mask={layer.attributes['emit-mask'] ?? ''} clear={() => set({ emit: 'area', 'emit-mask': null })} />
            </div>
          )}
        </Section>
      ))}
      <Section value="pictures" title={tr('scene.pictures')} sections={sections}><Worn layer={layer} /></Section>
      <Section value="life" title={tr('scene.life')} sections={sections}><Lives layer={layer} /></Section>
    </>
  );
}

// Where they are born: an edge, a part of the layer, or where an area painted for them is bright. That area is a mask of
// their own, made whole when it is chosen, to be painted or made one of the ready-made areas below.
function Born({ layer, a }: { layer: SceneLayer; a: CatalogAttribute }) {
  const s = scene()!, value = valueOf({ layer, of: 'particles' }, a), id = `sc-${layer.id}-emit`;
  const write = (v: string) => {
    if (v === value) return;
    if (v === 'mask') edit([{ do: 'maskAdd', id: layer.id + EMIT, ...maskSize(layer, s) }]);
    else edit([{ do: 'set', id: layer.id, values: { emit: v, 'emit-mask': null } }]);
  };
  return (
    <><span /><ChoiceField id={id} label={valueName('particles', 'emit')} value={value} modified={layer.attributes.emit !== undefined} onReset={() => write(a.default)}
      options={(a.words ?? []).map(w => ({ value: w, label: wordName(a, w) }))} write={write} /></>
  );
}

// The pictures they wear, each particle one of them; none, a soft dot.
function Worn({ layer }: { layer: SceneLayer }) {
  const s = scene()!, source = layer.attributes.source ?? '', most = theCatalog()?.most.worn ?? 8;
  // One a setting of the theme picks is the setting's to change.
  if (source.startsWith('$')) return null;
  const worn = source.split(' ').filter(Boolean);
  const keep = (list: string[]) => edit([{ do: 'set', id: layer.id, values: { source: list.length ? list.join(' ') : null } }]);
  return (
    <div className="worn">
      {!worn.length && <p className="worn-none">{tr('scene.pictures.none')}</p>}
      {worn.length > 0 && (
        <ul className="worn-list" aria-label={tr('scene.pictures')}>
          {worn.map(id => {
            const asset = s.assets.find(x => x.id === id);
            return (
              <li key={id}>
                {asset?.pixels ? <img src={`${ORIGIN}pixels/${asset.pixels}.png`} alt="" draggable={false} /> : <span className="worn-frames" />}
                <IconButton size="sm" label={tr('scene.pictures.remove')} icon={<Dismiss16Regular />} onClick={() => keep(worn.filter(x => x !== id))} />
              </li>
            );
          })}
        </ul>
      )}
      <Button size="sm" className="in-section" icon={<Add16Regular />} disabled={worn.length >= most} onClick={() => void wearPicture(layer.id)}>{tr('scene.pictures.add')}</Button>
    </div>
  );
}

/* --- curves over the particles' lives --- */
const LIVES = ['size', 'opacity', 'color'] as const;
type Life = (typeof LIVES)[number];
const hex2 = (n: number) => Math.round(Math.min(255, Math.max(0, n))).toString(16).padStart(2, '0').toUpperCase();
const channels = (c: string) => [1, 3, 5, 7].map(i => (c.length > i + 1 ? parseInt(c.slice(i, i + 2), 16) : 255));
// A multiple between two keys, as the curve goes straight from one to the next.
function between(a: SceneLifeKey, b: SceneLifeKey, at: number, color: boolean): string {
  const f = +b.at > +a.at ? (at - +a.at) / (+b.at - +a.at) : 0;
  if (!color) return String(+(+a.value + (+b.value - +a.value) * f).toFixed(3));
  const x = channels(a.value), y = channels(b.value);
  return '#' + x.map((v, i) => hex2(v + (y[i] - v) * f)).join('');
}
// What a curve starts as: where the older value at the end of a life would take them, or the same all their life.
function firstKeys(layer: SceneLayer, p: Life): SceneLifeKey[] {
  const at = layer.attributes, end = at[p + '-end'];
  if (p === 'color') {
    const from = channels(at.color?.startsWith('#') ? at.color : '#FFFFFF'), to = end?.startsWith('#') ? channels(end) : from;
    const last = '#' + to.map((v, i) => hex2(from[i] ? (Math.min(v, from[i]) / from[i]) * 255 : 255)).join('');
    return [{ at: '0', value: '#FFFFFF' }, { at: '1', value: last.endsWith('FF') ? last.slice(0, 7) : last }];
  }
  const was = p === 'size' ? +(at.size ?? NaN) : 1, last = end !== undefined && !end.startsWith('$') && was > 0 ? +end / was : 1;
  return [{ at: '0', value: '1' }, { at: '1', value: String(+Math.max(0, Math.min(p === 'size' ? 100 : 1, last)).toFixed(3)) }];
}
function Lives({ layer }: { layer: SceneLayer }) {
  return <>{LIVES.map(p => <LifeCurve key={p} layer={layer} p={p} />)}</>;
}
// A curve as a picture of it and its keys one under another: how far through their lives, and the multiple there.
function LifeCurve({ layer, p }: { layer: SceneLayer; p: Life }) {
  const keys = layer.life?.[p] ?? [], most = theCatalog()?.most.lifeKeys ?? 32, color = p === 'color', id = `life-${layer.id}-${p}`;
  const put = (list: SceneLifeKey[]) => edit([{ do: 'lifeSet', id: layer.id, property: p, keys: list }]);
  const smooth = keys.length > 0 && keys.every(k => k.ease === 'auto');
  const change = (i: number, k: Partial<SceneLifeKey>) => put(keys.map((x, j) => (j === i ? { ...x, ...k } : x)));
  // Another key where the keys are farthest apart, on the curve as it goes there.
  const add = () => {
    const ats = keys.map(k => +k.at), gaps = [ats[0], ...ats.slice(1).map((a, i) => a - ats[i]), 1 - ats[ats.length - 1]];
    const g = gaps.indexOf(Math.max(...gaps));
    const at = g === 0 ? ats[0] / 2 : g === keys.length ? (ats[keys.length - 1] + 1) / 2 : (ats[g - 1] + ats[g]) / 2;
    const value = g === 0 ? keys[0].value : g === keys.length ? keys[keys.length - 1].value : between(keys[g - 1], keys[g], at, color);
    const list = [...keys];
    list.splice(g, 0, { at: String(+at.toFixed(3)), value, ...(smooth ? { ease: 'auto' } : {}) });
    put(list);
  };
  return (
    <div className="life">
      <div className="props scene-props">
        <span /><ToggleField id={id} label={tr(`scene.life.${p}`)} value={keys.length > 0} write={on => put(on ? firstKeys(layer, p) : [])} />
      </div>
      {keys.length > 0 && (
        <>
          <LifeGraph keys={keys} color={color} />
          <div className="props scene-props">
            {keys.map((k, i) => {
              const low = i ? +keys[i - 1].at + 0.001 : 0, high = i < keys.length - 1 ? +keys[i + 1].at - 0.001 : 1;
              return (
                <LifeKey key={i} id={`${id}-${i}`} n={i + 1} k={k} color={color} p={p} low={low} high={high} change={x => change(i, x)}
                  remove={keys.length > 1 ? () => put(keys.filter((_, j) => j !== i)) : undefined} />
              );
            })}
            <span /><ChoiceField id={id + '-ease'} label={tr('scene.life.ease')} value={smooth ? 'auto' : 'linear'} modified={false} onReset={() => {}}
              options={[{ value: 'linear', label: tr('scene.life.linear') }, { value: 'auto', label: tr('scene.life.smooth') }]}
              write={v => put(keys.map(k => ({ at: k.at, value: k.value, ...(v === 'auto' ? { ease: 'auto' } : {}) })))} />
          </div>
          <Button size="sm" className="in-section" icon={<Add16Regular />} disabled={keys.length >= most} onClick={add}>{tr('scene.life.add')}</Button>
        </>
      )}
    </div>
  );
}
function LifeKey({ id, n, k, color, p, low, high, change, remove }: {
  id: string; n: number; k: SceneLifeKey; color: boolean; p: Life; low: number; high: number; change: (k: Partial<SceneLifeKey>) => void; remove?: () => void;
}) {
  const at = (
    <div className="life-at">
      <NumberInput id={id + '-at'} label={tr('scene.life.at')} value={+(+k.at * 100).toFixed(1)} min={low * 100} max={high * 100} step={1} digits={1} unit="%" onCommit={v => change({ at: String(+(v / 100).toFixed(4)) })} />
      {remove && <IconButton size="sm" label={tr('scene.life.remove')} icon={<Dismiss16Regular />} onClick={remove} />}
    </div>
  );
  return (
    <>
      <span /><Prop id={id + '-at'} label={tr('scene.life.key', { n })}>{at}</Prop>
      <span />
      {color ? <ColorField id={id + '-value'} label={tr('scene.life.value')} value={k.value} modified={false} onReset={() => {}} sub write={v => change({ value: v })} />
        : (
          <Prop id={id + '-value'} label={tr('scene.life.value')} sub>
            <NumberInput id={id + '-value'} label={tr('scene.life.value')} value={+(+k.value * 100).toFixed(1)} min={0} max={p === 'size' ? 10000 : 100} step={1} digits={1} unit="%"
              onCommit={v => change({ value: String(+(v / 100).toFixed(4)) })} />
          </Prop>
        )}
    </>
  );
}
// The curve drawn: a multiple from left (birth) to right (end), straight between keys; a colour as a band.
function LifeGraph({ keys, color }: { keys: SceneLifeKey[]; color: boolean }) {
  if (color) {
    const stops = keys.map(k => `${k.value.length === 9 ? k.value : k.value + 'FF'} ${(+k.at * 100).toFixed(1)}%`).join(', ');
    return <div className="life-band" aria-hidden="true" style={{ background: `linear-gradient(to right, ${keys.length > 1 ? stops : `${keys[0].value}, ${keys[0].value}`})` }} />;
  }
  const top = Math.max(1, ...keys.map(k => +k.value)), w = 200, h = 48;
  const y = (v: number) => (h - 2 - (v / top) * (h - 4)).toFixed(1), points = [
    `0,${y(+keys[0].value)}`, ...keys.map(k => `${(+k.at * w).toFixed(1)},${y(+k.value)}`), `${w},${y(+keys[keys.length - 1].value)}`,
  ].join(' ');
  return (
    <svg className="life-graph" viewBox={`0 0 ${w} ${h}`} preserveAspectRatio="none" aria-hidden="true">
      <line x1="0" x2={w} y1={y(1)} y2={y(1)} className="life-one" />
      <polyline points={points} />
      {keys.map((k, i) => <circle key={i} cx={(+k.at * w).toFixed(1)} cy={y(+k.value)} r="2.5" />)}
    </svg>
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
// Under the wallpaper's own fields: its effects. With them, what lets go of it.
export function GroundEffects() {
  useStore();
  return <EffectStack layer={groundOf()} />;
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
