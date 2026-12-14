// The tools that make an area (areatool.ts) outside the stage: their choices in the strip over it, and in the right
// column what the brush is set to and what can be done to the whole area.
import { useEffect, useState, useSyncExternalStore } from 'react';
import { Cut16Regular, Eye16Regular, EyeOff16Regular, PaintBrush16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import { Button, IconButton, NumberInput, Segmented, Slider } from '../ui/controls';
import { areaShown, onArea } from './areapointer';
import { AREA_SIZES, areaRef, areaSize, cutOut, setAreaTool, shapeArea, takeArea, useAreaTool, type AreaLook, type AreaWay } from './areatool';
import { Prop, ToggleField } from './fields';
import { canAnimate, effectOf, EMIT } from './scene';
import { Head } from './SceneView';
import { effectLabel, layerName } from './scenewords';
import { Section, useSections } from './sections';
import { withKey } from './shortcuts';

// Whether there is any of the area worked on.
const some = () => !!areaShown()?.width && !areaShown()!.empty;
export const useSome = () => useSyncExternalStore(onArea, some);

/* --- the strip over the stage --- */
export function CutTaker() {
  useStore();
  const tool = useAreaTool();
  return (
    <Button size="sm" variant={tool.on === 'cut' ? 'primary' : 'ghost'} icon={<Cut16Regular />} aria-pressed={tool.on === 'cut'} disabled={!canAnimate()} tip={withKey(tr('tools.cut.tip'), 'tool.cut')} aria-label={tr('tools.cut')} onClick={() => void takeArea('cut')}>
      <span className="word">{tr('tools.cut')}</span>
    </Button>
  );
}
// Always in its place in the strip; it can be used while something is selected that has an area to paint.
export function BrushTaker() {
  useStore();
  const on = useAreaTool().on === 'brush';
  return (
    <Button size="sm" variant={on ? 'primary' : 'ghost'} icon={<PaintBrush16Regular />} aria-pressed={on} disabled={!areaRef('brush')} tip={withKey(tr('tools.area.tip'), 'tool.mask')} aria-label={tr('scene.area')} onClick={() => void takeArea('brush')}>
      <span className="word">{tr('scene.area')}</span>
    </Button>
  );
}
export function AreaStrip() {
  const tool = useAreaTool(), there = useSome();
  return (
    <>
      <Segmented label={tr('area.way')} value={tool.way} onChange={v => setAreaTool({ way: v as AreaWay })}
        options={[{ value: 'pick', label: tr('area.pick') }, { value: 'paint', label: tr('area.paint') }, { value: 'erase', label: tr('area.erase') }]} />
      <IconButton size="sm" label={tr(tool.shown ? 'area.hide' : 'area.show')} icon={tool.shown ? <Eye16Regular /> : <EyeOff16Regular />} onClick={() => setAreaTool({ shown: !tool.shown })} />
      <Button size="sm" variant="ghost" disabled={!there} onClick={() => void shapeArea('clear')}>{tr('area.clear')}</Button>
      {tool.on === 'cut' && <Button size="sm" variant="primary" className="cut-out" disabled={!there || tool.working > 0} onClick={() => void cutOut()}>{tr('area.cut')}</Button>}
    </>
  );
}

/* --- the right column --- */
export function AreaView() {
  useStore();
  const tool = useAreaTool(), ref = areaRef(), sections = useSections('area', ['cut', 'brush', 'area']), there = useSome(), [pixels, setPixels] = useState(2);
  const size = ref ? areaSize(ref) : { width: 1, height: 1 }, long = Math.max(size.width, size.height);
  useEffect(() => setPixels(Math.max(1, Math.round(long / 1500))), [long]);
  if (!ref || !tool.on) return null;
  const on = tool.on;
  const effect = ref.chosen ? undefined : effectOf(ref.layer, 'fx:' + ref.on), name = effect ? effectLabel(ref.layer, effect) : layerName(ref.layer);
  const title = tool.on === 'cut' ? tr('tools.cut') : ref.on.endsWith(EMIT) ? tr('scene.born') : tr('scene.area');
  const percent = (id: string, label: string, value: number, set: (v: number) => void, least = 0) => (
    <Prop id={id} label={label} summary={`${Math.round(value * 100)} %`}>
      <Slider id={id} label={label} min={least} max={1} step={0.01} value={value} onChange={set} onDone={() => {}} />
      <NumberInput label={label} value={Math.round(value * 100)} min={least * 100} max={100} step={1} digits={0} unit="%" onCommit={v => set(v / 100)} />
    </Prop>
  );
  const act = (how: Parameters<typeof shapeArea>[0]) => <Button size="sm" disabled={!there} onClick={() => void shapeArea(how, pixels / long)}>{tr(`area.${how}`)}</Button>;
  return (
    <>
      <Head title={title} path={[{ label: name, go: () => setAreaTool({ on: '' }) }]} />
      <Section value="brush" title={tr('area.paint')} sections={sections}>
        <div className="props">
          <Prop id="area-size" label={tr('area.size')} summary={`${Math.round(tool.size * long * 2)} px`}>
            <Slider id="area-size" label={tr('area.size')} min={AREA_SIZES.least} max={AREA_SIZES.most} step={0.001} proportional value={tool.size} onChange={v => setAreaTool({ size: v })} onDone={() => {}} />
            <NumberInput label={tr('area.size')} value={Math.round(tool.size * long * 2)} min={Math.ceil(AREA_SIZES.least * long * 2)} max={Math.floor(AREA_SIZES.most * long * 2)} step={1} digits={0} unit="px" onCommit={v => setAreaTool({ size: v / long / 2 })} />
          </Prop>
          {percent('area-softness', tr('area.softness'), tool.softness, softness => setAreaTool({ softness }))}
          {percent('area-strength', tr('area.strength'), tool.strength, strength => setAreaTool({ strength }), 0.05)}
          <ToggleField id="area-keep" label={tr('area.keep')} value={tool.keep} write={keep => setAreaTool({ keep })} />
        </div>
      </Section>
      <Section value="area" title={tr('area.whole')} sections={sections}>
        <div className="props area-view">
          <Prop id="area-view" label={tr('area.view')}>
            <Segmented id="area-view" label={tr('area.view')} value={tool.view[on]} onChange={v => setAreaTool({ shown: true, view: { ...tool.view, [on]: v as AreaLook } })}
              options={[{ value: 'dim', label: tr('area.view.dim') }, { value: 'tint', label: tr('area.view.tint') }]} />
          </Prop>
        </div>
        <div className="area-acts">
          <Button size="sm" disabled={!there && ref.chosen} onClick={() => void shapeArea('invert')}>{tr('area.invert')}</Button>
          {act('holes')}
          {act('specks')}
        </div>
        <div className="props area-edge">
          <Prop id="area-pixels" label={tr('area.pixels')}><NumberInput id="area-pixels" label={tr('area.pixels')} value={pixels} min={1} max={Math.floor(long / 10)} step={1} digits={0} unit="px" onCommit={setPixels} /></Prop>
        </div>
        <div className="area-acts">{act('grow')}{act('shrink')}{act('feather')}</div>
      </Section>
      {tool.on === 'cut' && (
        <Section value="cut" title={tr('layers.title')} sections={sections}>
          <div className="props"><ToggleField id="area-fill" label={tr('area.fill')} value={tool.fill} write={fill => setAreaTool({ fill })} /></div>
        </Section>
      )}
    </>
  );
}
