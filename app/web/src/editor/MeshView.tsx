// The mesh of a layer's rig in the right column, while the bone tool works on it: how close together its points are,
// how far it reaches past the picture, how many vertices that made, and the brush that paints where they lie closer
// still and what the bones that sway may not move. The rig is made again when any of it changes, in the same step
// (app/src/host_rig.cpp CheckRigs).
import { t as tr } from '../i18n';
import { select, useStore } from '../store';
import type { SceneLayer } from '../types';
import { Button, NumberInput, Slider } from '../ui/controls';
import { AREA_SIZES, areaSize, areaRef, setAreaTool, shapeArea, useAreaTool } from './areatool';
import { useSome } from './AreaView';
import { useBoneTool } from './bonetool';
import { Prop } from './fields';
import { useMeshShown } from './MeshMarks';
import { edit, scene } from './scene';
import { range, SceneNumber } from './scenefields';
import { Head } from './SceneView';
import { layerName } from './scenewords';
import { Section, useSections } from './sections';

// How the mesh is made by itself (app/src/projectfolder.h MeshSetup), and the margin it has then, as a part of the
// picture's longer side (common/src/rig_mesh.cpp kMargin).
const PLAIN = { detail: 1, margin: 0, finer: '', still: '', effects: 0, locked: false }, MARGIN = 0.015;

export function MeshView({ layer }: { layer: SceneLayer }) {
  useStore();
  const tool = useBoneTool(), area = useAreaTool(), mesh = useMeshShown(), there = useSome(), sections = useSections('mesh', ['mesh', 'brush']);
  const s = scene(), rig = s?.assets.find(a => a.id === layer.attributes.rig), setup = rig?.mesh ?? PLAIN;
  const ref = areaRef(), size = ref ? areaSize(ref) : { width: 1, height: 1 }, long = Math.max(size.width, size.height, 1);
  const id = layer.id, vertices = mesh?.layer === id ? mesh.points.length / 2 : null;
  // Where the person set none, the margin is as wide as it is by itself, or as far as the layer's effects push its picture.
  const margin = setup.margin > 0 ? setup.margin : Math.max(MARGIN, (setup.effects * size.height) / long);
  const percent = (key: string, label: string, value: number, set: (v: number) => void, least = 0) => (
    <Prop id={key} label={label} summary={`${Math.round(value * 100)} %`}>
      <Slider id={key} label={label} min={least} max={1} step={0.01} value={value} onChange={set} onDone={() => {}} />
      <NumberInput label={label} value={Math.round(value * 100)} min={least * 100} max={100} step={1} digits={0} unit="%" onCommit={v => set(v / 100)} />
    </Prop>
  );
  return (
    <>
      <Head title={tr('bones.mesh')} path={[{ label: layerName(layer), go: () => select(id) }]} />
      <Section value="mesh" title={tr('bones.mesh')} sections={sections}>
        {/* A locked mesh is not made anew: how it would be made changes nothing until it is let go. */}
        <div className="props" inert={!!setup.locked}>
          <SceneNumber id="mesh-detail" label={tr('bones.mesh.detail')} value={setup.detail} scale={range(0.5, 3, 100, 0, '%')}
            modified={setup.detail !== 1} onReset={() => void edit([{ do: 'meshSet', id, values: { detail: null } }])}
            change={detail => [{ do: 'meshSet', id, values: { detail } }]} />
          <SceneNumber id="mesh-margin" label={tr('bones.mesh.margin')} value={margin} scale={range(0, 0.05, long, 0, 'px', { max: 0.1 })}
            modified={setup.margin > 0} onReset={() => void edit([{ do: 'meshSet', id, values: { margin: null } }])}
            change={v => [{ do: 'meshSet', id, values: { margin: Math.max(0.0001, v) } }]} />
          <Prop id="mesh-count" label={tr('bones.mesh.count')} summary={vertices === null ? null : String(vertices)}>
            <output id="mesh-count" className="prop-output">{vertices ?? '…'}</output>
          </Prop>
        </div>
      </Section>
      <Section value="brush" title={tr(tool.mask === 'still' ? 'bones.mesh.still' : 'bones.mesh.finer')} sections={sections}>
        <div className="props">
          <Prop id="mesh-size" label={tr('area.size')} summary={`${Math.round(area.size * long * 2)} px`}>
            <Slider id="mesh-size" label={tr('area.size')} min={AREA_SIZES.least} max={AREA_SIZES.most} step={0.001} proportional value={area.size} onChange={v => setAreaTool({ size: v })} onDone={() => {}} />
            <NumberInput label={tr('area.size')} value={Math.round(area.size * long * 2)} min={Math.ceil(AREA_SIZES.least * long * 2)} max={Math.floor(AREA_SIZES.most * long * 2)} step={1} digits={0} unit="px" onCommit={v => setAreaTool({ size: v / long / 2 })} />
          </Prop>
          {percent('mesh-softness', tr('area.softness'), area.softness, softness => setAreaTool({ softness }))}
          {percent('mesh-strength', tr('area.strength'), area.strength, strength => setAreaTool({ strength }), 0.05)}
        </div>
        <Button size="sm" className="in-section" disabled={!there} onClick={() => void shapeArea('clear')}>{tr('bones.mesh.clear')}</Button>
      </Section>
    </>
  );
}
