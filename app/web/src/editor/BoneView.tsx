// The bones of a layer of the project's picture outside the stage: the tool's settings in the strip over it, and in
// the right column the chain that is selected.
import { useCallback, useLayoutEffect, useRef, useState, type RefObject } from 'react';
import { MenuItem, Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
import { Add16Regular, ArrowCounterclockwise16Regular, ArrowResetRegular, Cursor16Regular, MoreHorizontal16Regular, Subtract16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { select, useStore } from '../store';
import type { BoneChain, SceneLayer } from '../types';
import { Button, IconButton, Segmented, Select, Switch } from '../ui/controls';
import { AreaStrip, BrushTaker, CutTaker } from './AreaView';
import { leaveArea, setAreaTool, useAreaTool, type AreaWay } from './areatool';
import { dropBone, hangBone, removeChain } from './bonehand';
import { joinBones, splitBone } from './bonepointer';
import { leaveBones, setBoneMode, setBoneTool, takeBones, useBoneTool, type BoneMode, type Brush, type MeshMask, type ShapeTool } from './bonetool';
import { boneKey, boneLabel, boneLabelIn, countOf, parentOf, parentsOf, type BoneAt } from './bonetree';
import { WeightSections } from './BoneWeights';
import { bodyOf, swayOf } from './bakeable';
import { BakeKeys } from './BakeKeys';
import { ChoiceField } from './fields';
import { bend, beside, bodyMotion, boneId, boneLayer, boneOf, BREATH, HEAD, holds, isBody, rootOf, setBodyMotion, startSway, stopSway, swayBeside, turnBodyMotion, WINDS, type BodyMotion } from './rig';
import { askCatalog, canAnimate, chainOf, chainsOf, edit, scene, theCatalog, type Values } from './scene';
import { boneIcon } from './sceneicons';
import { holderOf, POSE, posedBone, PROPERTIES, resetPose } from './posing';
import { addedTo } from './sheet';
import { setTarget, targetOf, useKeying } from './keying';
import { trackName } from './keyframes';
import { PhysicsSection } from './PhysicsView';
import { saveAsPreset } from './ownpresets';
import { physicsOf } from './physics';
import { PresetPick, useLit } from './PresetPick';
import { range, saidValue, SceneField, SceneNumber, valueOf, type Owner } from './scenefields';
import { Head } from './SceneView';
import { layerName, valueDetail, valueName } from './scenewords';
import { Section, useSections, type Sections } from './sections';

const MOST = 12;  // bones in a chain (app/src/rigedit.cpp kMostParts)

/* --- the strip over the stage --- */
// How much of the strip gives way so that it fits the stage's width, in this order: nothing; the words of the
// buttons (their icons stay, the words are in their tooltips); what the chosen tool is set to, which goes into a
// menu at the strip's end; and then the tools other than the chosen one, which go into that menu too. Measured
// rather than set by the window's width, since how long the words are depends on the language and on which tool
// is chosen.
const FOLDED = 2, LAST = 3;
function useFit(strip: RefObject<HTMLDivElement | null>) {
  const [fit, setFit] = useState(0);
  const measure = useCallback(() => {
    const el = strip.current;
    if (!el) return;
    let k = 0;
    for (; k < LAST; k++) {
      el.dataset.fit = String(k);
      if (el.scrollWidth <= el.clientWidth + 1) break;
    }
    el.dataset.fit = String(k);
    setFit(k);
  }, [strip]);
  // Again after every change of what the strip holds, and whenever the stage's column changes width.
  useLayoutEffect(measure);
  useLayoutEffect(() => {
    const parent = strip.current?.parentElement;
    if (!parent) return;
    const watch = new ResizeObserver(measure);
    watch.observe(parent);
    return () => watch.disconnect();
  }, [measure, strip]);
  return fit;
}

export function StageTools() {
  useStore();
  const area = useAreaTool().on, tool = useBoneTool(), strip = useRef<HTMLDivElement>(null), fit = useFit(strip);
  const options = area ? <AreaStrip /> : tool.on ? <BoneOptions /> : null;
  return (
    <div ref={strip} className="tools" role="toolbar" aria-label={tr('tools.label')} data-fit={fit}>
      <Takers />
      {options && (
        <>
          <span className="vsep" />
          {/* In the strip while it fits, otherwise in the menu; the strip keeps them to be measured. */}
          <div className="tool-options">{options}</div>
        </>
      )}
      {/* Kept in the strip, hidden while nothing is folded, so that it is measured with the rest. */}
      {(options || fit === LAST) && (
        <Popover positioning={{ position: 'below', align: 'end', offset: 6 }} trapFocus>
          <PopoverTrigger disableButtonEnhancement>
            <IconButton size="sm" className="tool-more" label={tr('common.more')} icon={<MoreHorizontal16Regular />} />
          </PopoverTrigger>
          <PopoverSurface className="pop tools-pop" aria-label={tr('tools.label')}>
            {fit === LAST && <div className="tool-row"><Takers /></div>}
            {fit >= FOLDED && options && <div className="tool-row wraps">{options}</div>}
          </PopoverSurface>
        </Popover>
      )}
    </div>
  );
}

function Takers() {
  useStore();
  const area = useAreaTool().on, tool = useBoneTool();
  return (
    <>
      <Button size="sm" variant={tool.on || area ? 'ghost' : 'primary'} icon={<Cursor16Regular />} aria-pressed={!tool.on && !area} title={tr('tools.select.tip')} aria-label={tr('tools.select')} onClick={() => { leaveBones(); leaveArea(); }}>
        <span className="word">{tr('tools.select')}</span>
      </Button>
      <CutTaker />
      <Button size="sm" variant={tool.on ? 'primary' : 'ghost'} icon={boneIcon} aria-pressed={tool.on} disabled={!canAnimate()} title={tr('tools.bones.tip')} aria-label={tr('tools.bones')} onClick={() => void takeBones()}>
        <span className="word">{tr('tools.bones')}</span>
      </Button>
      <BrushTaker />
    </>
  );
}

// Which track takes what is posed, for each value the pointer sets that has additive ones.
function PoseTargets() {
  useKeying();
  const s = scene(), now = posedBone(), way = useBoneTool().way;
  if (!s || !now) return null;
  const id = holderOf(now.layer, now.bone);
  return PROPERTIES[way].map(property => {
    const all = addedTo(s, id, property), ref = { id, property }, label = way === 'move' ? `${tr('track.target')} ${valueName('bone', property)}` : tr('track.target');
    return all.length > 0 && (
      <label key={property} className="tool-field"><span>{label}</span>
        <Select size="sm" className="pose-target" label={label} value={targetOf(ref, s)?.ref.track ?? ''} onChange={track => setTarget(track ? { ...ref, track } : ref)}
          options={[{ value: '', label: tr('bake.into.main') }, ...all.map(m => ({ value: m.id!, label: trackName(id, m.id!, s) }))]} />
      </label>
    );
  });
}

// What the bones tool is set to, after the tools.
function BoneOptions() {
  const s = useStore(), tool = useBoneTool(), area = useAreaTool(), layer = boneLayer(), chain = chainOf(layer, s.sel.part), at = tool.joint;
  const locked = !!s.project?.scene?.assets.find(a => a.id === layer?.attributes.rig)?.mesh?.locked;
  return (
        <>
          <Segmented label={tr('bones.mode')} value={tool.mode} onChange={mode => setBoneMode(mode as BoneMode)}
            options={[{ value: 'adjust', label: tr('bones.adjust') }, { value: 'add', label: tr('bones.add') }, { value: 'weights', label: tr('bones.weights'), disabled: !chainsOf(layer).length },
              { value: 'pose', label: tr('bones.pose'), disabled: !chainsOf(layer).length },
              { value: 'mesh', label: tr('bones.mesh'), disabled: !layer?.attributes.rig }, { value: 'shapes', label: tr('bones.shapes'), disabled: !layer?.attributes.rig }]} />
          {tool.mode === 'shapes' && (
            <>
              {/* The eyes are framed with the mesh out of the way; it is shown again by its switch. */}
              <Segmented label={tr('bones.shape.tool')} value={tool.shaping} onChange={v => setBoneTool({ shaping: v as ShapeTool, ...(v === 'eyes' && tool.shaping !== 'eyes' ? { mesh: false } : {}) })}
                options={[{ value: 'view', label: tr('bones.shape.view') }, { value: 'push', label: tr('bones.shape.push') }, { value: 'smooth', label: tr('bones.shape.smooth') },
                  { value: 'restore', label: tr('bones.shape.restore') }, { value: 'vertices', label: tr('bones.shape.vertices'), disabled: !locked }, { value: 'eyes', label: tr('bones.shape.eyes') }]} />
              {tool.shaping !== 'view' && tool.shaping !== 'vertices' && tool.shaping !== 'eyes' && (
                <label className="tool-field"><span>{tr('bones.shape.symmetric')}</span>
                  <Switch label={tr('bones.shape.symmetric')} checked={tool.symmetric} onChange={symmetric => setBoneTool({ symmetric })} />
                </label>
              )}
            </>
          )}
          {(tool.mode === 'mesh' || tool.mode === 'shapes') && (
            <label className="tool-field"><span>{tr('bones.mesh.lock')}</span>
              <Switch label={tr('bones.mesh.lock')} checked={locked} disabled={!layer?.attributes.rig} onChange={on => {
                if (!on && tool.shaping === 'vertices') setBoneTool({ shaping: 'push' });
                void edit([{ do: 'meshSet', id: layer!.id, values: { locked: on } }]);
              }} />
            </label>
          )}
          {tool.mode === 'mesh' && (
            <>
              <Segmented label={tr('bones.mesh.mask')} value={tool.mask} onChange={v => setBoneTool({ mask: v as MeshMask })}
                options={[{ value: 'finer', label: tr('bones.mesh.finer') }, { value: 'still', label: tr('bones.mesh.still') }]} />
              <Segmented label={tr('area.way')} value={area.way === 'erase' ? 'erase' : 'paint'} onChange={v => setAreaTool({ way: v as AreaWay })}
                options={[{ value: 'paint', label: tr('area.paint') }, { value: 'erase', label: tr('area.erase') }]} />
            </>
          )}
          {tool.mode !== 'pose' && (
            <label className="tool-field"><span>{tr('bones.mesh.show')}</span>
              <Switch label={tr('bones.mesh.show')} checked={tool.mesh} disabled={!layer?.attributes.rig} onChange={mesh => setBoneTool({ mesh })} />
            </label>
          )}
          {tool.mode === 'pose' && (
            <>
              <Segmented label={tr('bones.pose.way')} value={tool.way} onChange={v => setBoneTool({ way: v as 'turn' | 'move' })}
                options={[{ value: 'turn', label: tr('bones.pose.turn') }, { value: 'move', label: tr('bones.pose.move') }]} />
              <PoseTargets />
              <Button size="sm" variant="ghost" aria-label={tr('bones.pose.reset')} title={tr('bones.pose.reset')} icon={<ArrowCounterclockwise16Regular />} disabled={!posedBone()} onClick={() => void resetPose(false)}>
                <span className="word">{tr('bones.pose.reset')}</span>
              </Button>
              <Button size="sm" variant="ghost" aria-label={tr('bones.pose.reset_all')} title={tr('bones.pose.reset_all')} icon={<ArrowResetRegular fontSize={16} />} disabled={!chainsOf(layer).length} onClick={() => void resetPose(true)}>
                <span className="word">{tr('bones.pose.reset_all')}</span>
              </Button>
            </>
          )}
          {tool.mode === 'weights' && (
            <Segmented label={tr('bones.brush')} value={tool.brush} onChange={v => setBoneTool({ brush: v as Brush })}
              options={[{ value: 'raise', label: tr('bones.raise') }, { value: 'lower', label: tr('bones.lower') }, { value: 'smooth', label: tr('bones.smooth') }]} />
          )}
          {tool.mode === 'add' && (
            <>
              <Segmented label={tr('bones.add.what')} value={tool.single ? 'bone' : 'chain'} onChange={v => setBoneTool({ single: v === 'bone' })}
                options={[{ value: 'chain', label: tr('bones.add.chain') }, { value: 'bone', label: tr('bones.add.bone') }]} />
              <Segmented label={tr('bones.kind')} value={tool.stiff ? 'stiff' : 'soft'} onChange={v => setBoneTool({ stiff: v === 'stiff' })} options={kinds()} />
              {!tool.single && (
                <label className="tool-field"><span>{tr('bones.parts')}</span>
                  <Select size="sm" label={tr('bones.parts')} value={String(tool.parts)} onChange={v => setBoneTool({ parts: +v })}
                    options={Array.from({ length: MOST + 1 }, (_, i) => ({ value: String(i), label: i ? String(i) : tr('bones.parts.auto') }))} />
                </label>
              )}
            </>
          )}
          {tool.mode === 'adjust' && (
            <>
              <Button size="sm" variant="ghost" aria-label={tr('bones.split')} title={`${tr('bones.split')} (Insert)`} icon={<Add16Regular />} disabled={!layer || !chain || at === null || chain.joints.length > MOST}
                onClick={() => void splitBone(layer!.id, chain!.id, Math.min(at!, chain!.joints.length - 2))}>
                <span className="word">{tr('bones.split')}</span>
              </Button>
              <Button size="sm" variant="ghost" aria-label={tr('bones.join')} title={`${tr('bones.join')} (Delete)`} icon={<Subtract16Regular />} disabled={!layer || !chain || at === null || chain.joints.length < 3}
                onClick={() => { void joinBones(layer!.id, chain!.id, at!); setBoneTool({ joint: null }); }}>
                <span className="word">{tr('bones.join')}</span>
              </Button>
            </>
          )}
        </>
  );
}
const kinds = () => [{ value: 'soft', label: tr('bones.soft') }, { value: 'stiff', label: tr('bones.stiff') }];

/* --- the chain that is selected --- */
export function ChainView({ layer, chain }: { layer: SceneLayer; chain: BoneChain }) {
  useStore();
  askCatalog();
  const tool = useBoneTool();
  const sections = useSections('bone', ['pose', 'sway', 'physics', 'breath', 'head', 'bone']), bone = boneOf(layer, chain.id);
  // Where bones are posed the panel is the picked one's, else the chain's.
  const chains = chainsOf(layer), posing = tool.on && tool.mode === 'pose', one: BoneAt = { chain: chain.id, at: Math.min(tool.bone ?? 0, countOf(chain) - 1) }, alone = countOf(chain) === 1;
  const of: BoneAt = posing ? one : { chain: chain.id, at: 0 }, on = parentOf(chains, of), parents = parentsOf(chains, of), name = alone ? boneLabel(chain, 0) : chain.name;
  const head = (
    <Head title={posing ? boneLabel(chain, one.at) : name} path={[{ label: layerName(layer), go: () => select(layer.id) }, ...(posing && !alone ? [{ label: name, go: () => setBoneTool({ mode: 'adjust' }) }] : [])]}
      menu={<ChainItems layer={layer} chain={chain} bone={posing && !alone ? one : null} />} />
  );
  if (tool.on && tool.mode === 'weights') return <>{head}<WeightSections layer={layer} chain={chain} /></>;
  return (
    <>
      {head}
      <PoseSection layer={layer} chain={chain} bone={one} pick={!posing} sections={sections} />
      {isBody(chain) && <BodySection layer={layer} chain={chain} m={BREATH} value="breath" title={tr('ready.breathing')} sections={sections} scale={range(0.001, 0.04, 100, 1, '%', { max: 0.1 })} />}
      {isBody(chain) && <BodySection layer={layer} chain={chain} m={HEAD} value="head" title={tr('bones.head')} sections={sections} scale={range(0.1, 8, 1, 1, '\u00b0', { max: 30 })} />}
      <Section value="sway" title={tr('bones.sway')} sections={sections} turn={{ on: bone.sways, set: on => void (on ? startSway(layer, chain.id) : stopSway(layer, chain.id)) }}>
        {bone.sways && <SwayFields layer={layer} chain={chain} />}
      </Section>
      <PhysicsSection layer={layer} chain={chain} sections={sections} />
      <Section value="bone" title={tr('bones.bone')} sections={sections}>
        <div className="props">
          <ChoiceField id="bone-kind" label={tr('bones.kind')} value={chain.stiff ? 'stiff' : 'soft'} modified={false} onReset={() => {}} options={kinds()} write={v => void bend(layer.id, [{ do: 'stiff', chain: chain.id, on: v === 'stiff' }])} />
          <ChoiceField id="bone-parts" label={tr('bones.parts')} value={String(chain.joints.length - 1)} modified={false} onReset={() => {}}
            options={Array.from({ length: Math.max(MOST, chain.joints.length - 1) }, (_, i) => ({ value: String(i + 1), label: String(i + 1) }))} write={v => void bend(layer.id, [{ do: 'parts', chain: chain.id, parts: +v }])} />
          {parents.length > 0 && (
            <ChoiceField id="bone-parent" label={tr('bones.parent')} value={on ? boneKey(on.chain, on.at) : ''} modified={false} onReset={() => {}}
              options={[{ value: '', label: tr('unit.none') }, ...parents.map(b => ({ value: boneKey(b.chain, b.at), label: boneLabelIn(chains, b) }))]}
              write={v => void hangBone(layer, of, parents.find(b => boneKey(b.chain, b.at) === v) ?? null)} />
          )}
        </div>
      </Section>
    </>
  );
}

// How a chain sways, here and where its bar on the timeline is pressed (TrackBinding.tsx).
export function SwayFields({ layer, chain }: { layer: SceneLayer; chain: BoneChain }) {
  const list = theCatalog()?.layers.sway ?? [], bone = boneOf(layer, chain.id), id = boneId(layer, chain.id);
  const values = Object.fromEntries(Object.entries(bone.values).filter(([k]) => k.startsWith('sway.')).map(([k, v]) => [k.slice(5), v]));
  const o: Owner = { layer, of: 'sway', bone: { id, name: chain.name, values, motions: bone.motions, before: 'sway.' } };
  const find = (name: string) => list.find(a => a.name === name);
  const period = find('period'), swings = +(values.swings ?? 1), others = beside(layer, chain), s = scene(), periodLit = useLit(id, 'period');
  // A wind is written for three swings; this chain may repeat after another number of them.
  const said = (v: Values) => `${valueName('sway', 'strength')} ${saidValue(o, find('strength')!, Number(v.strength))} · ${valueName('sway', 'period')} ${(Number(v.period) / 3).toFixed(1)} ${tr('unit.seconds')}`;
  // What a wind sets is free to be set: no sound has it; and where a setting has it, no wind is offered.
  const free = !bone.motions.some(m => m.property === 'sway.strength' && (m.kind === 'drive' || m.kind === 'keys'));
  if (!period) return null;
  return (
    <>
      <div className="props scene-props">
        {/* The period is said for one swing, whatever the number of them after which it repeats. */}
        <PresetPick id={`wind-${id}`} of={{ kind: 'sway', layer, bone: rootOf(chain.id) }} owner={id} label={tr('bones.wind')} presets={values.strength?.startsWith('$') ? [] : WINDS} free={free} said={said}
          has={name => (name === 'period' ? String((+valueOf(o, period) / swings) * 3) : valueOf(o, find(name)!))}
          edits={v => [{ do: 'boneSet', id, values: { 'sway.strength': v.strength, 'sway.period': +((Number(v.period) / 3) * swings).toFixed(4) } }]} />
        <SceneField o={o} a={find('strength')!} />
        <span />
        <SceneNumber id="bone-period" label={valueName('sway', 'period')} detail={valueDetail('sway', 'period')} value={+valueOf(o, period) / swings} lit={periodLit} scale={range(0.5, 12, 1, 1, tr('unit.seconds'), { min: 0.2, max: 60, bend: 1.6 })}
          change={v => [{ do: 'boneSet', id, values: { 'sway.period': +(v * swings).toFixed(4) } }]} />
        {['lag', 'phase', 'irregularity', 'lean'].map(n => find(n)).map(a => a && <SceneField key={a.name} o={o} a={a} />)}
      </div>
      {s && <BakeKeys what={swayOf(s, layer, chain, +valueOf(o, period))} name={tr('bones.sway')} />}
      {others.length > 0 && <Button size="sm" className="in-section" onClick={() => void swayBeside(layer, chain)}>{tr('bones.sway.beside')}</Button>}
    </>
  );
}

// A bone's own rotation, place and scale at the playhead, with their key frames. `pick`: which bone of the chain is chosen
// here, where the panel is not already that bone's.
function PoseSection({ layer, chain, bone, pick, sections }: { layer: SceneLayer; chain: BoneChain; bone: BoneAt; pick: boolean; sections: Sections }) {
  const key = boneKey(bone.chain, bone.at), said = layer.bones?.find(b => b.id === key), list = theCatalog()?.layers.bone ?? [];
  const o: Owner = { layer, of: 'bone', bone: { id: `${layer.id}/${key}`, name: boneLabel(chain, bone.at), values: said?.values ?? {}, motions: said?.motions ?? [], before: '' } };
  return (
    <Section value="pose" title={tr('bones.pose')} sections={sections}>
      <div className="props scene-props">
        {pick && countOf(chain) > 1 && (
          <>
            <span />
            <ChoiceField id="pose-bone" label={tr('bones.bone')} value={String(bone.at)} modified={false} onReset={() => {}}
              options={Array.from({ length: countOf(chain) }, (_, i) => ({ value: String(i), label: boneLabel(chain, i) }))} write={v => setBoneTool({ bone: +v })} />
          </>
        )}
        {POSE.map(n => list.find(a => a.name === n)).map(a => a && <SceneField key={`${key} ${a.name}`} o={o} a={a} />)}
      </div>
    </Section>
  );
}

function BodySection({ layer, chain, m, value, title, sections, scale }: { layer: SceneLayer; chain: BoneChain; m: BodyMotion; value: string; title: string; sections: Sections; scale: ReturnType<typeof range> }) {
  const now = bodyMotion(layer, chain, m), s = scene();
  return (
    <Section value={value} title={title} sections={sections} turn={{ on: !!now, set: on => void turnBodyMotion(layer, chain, m, on) }}>
      {now && (
        <div className="props scene-props">
          <span />
          <SceneNumber id={`${value}-amplitude`} label={valueName('sway', 'strength')} value={now.amplitude} scale={scale} change={amplitude => setBodyMotion(layer, chain, m, { amplitude })} />
          <span />
          <SceneNumber id={`${value}-period`} label={valueName('sway', 'period')} value={now.period} scale={range(1, 12, 1, 1, tr('unit.seconds'), { min: 0.5, max: 60 })} change={period => setBodyMotion(layer, chain, m, { period })} />
        </div>
      )}
      {now && s && <BakeKeys what={bodyOf(s, layer, chain, m)} name={title} />}
    </Section>
  );
}

// `bone`: one of several of the chain, where that is what was picked.
export function ChainItems({ layer, chain, bone, onRename }: { layer: SceneLayer; chain: BoneChain; bone?: BoneAt | null; onRename?: () => void }) {
  return (
    <>
      {onRename && <MenuItem secondaryContent="F2" onClick={onRename}>{tr('layers.rename')}</MenuItem>}
      {!holds(chain) && beside(layer, chain).length > 0 && boneOf(layer, chain.id).sways && <MenuItem onClick={() => void swayBeside(layer, chain)}>{tr('bones.sway.beside')}</MenuItem>}
      {boneOf(layer, chain.id).sways && <MenuItem onClick={() => saveAsPreset({ kind: 'sway', layer, bone: rootOf(chain.id) }, `${chain.name} · ${tr('bones.sway')}`)}>{tr('preset.save_sway')}</MenuItem>}
      {physicsOf(scene(), layer, chain) && <MenuItem onClick={() => saveAsPreset({ kind: 'physics', layer, bone: rootOf(chain.id) }, `${chain.name} · ${tr('bones.physics')}`)}>{tr('preset.save_physics')}</MenuItem>}
      {bone && <MenuItem secondaryContent="Delete" onClick={() => void dropBone(layer, bone)}>{tr('bones.delete')}</MenuItem>}
      <MenuItem secondaryContent={bone ? undefined : 'Delete'} onClick={() => void removeChain(layer, chain.id)}>{tr(bone ? 'bones.delete_chain' : 'layers.delete')}</MenuItem>
    </>
  );
}
