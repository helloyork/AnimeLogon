// The shapes of a layer's rig in the right column (types.ts RigShape): while the bone tool shapes them, the list of them,
// the weight of the one selected, and the deform brush; and in the layer's own properties, the weight of each. A shape's
// weight is a value like any other: it has keys, bindings and may be offered to whoever uses the theme.
import { useEffect, useRef, useState, type KeyboardEvent as ReactKeyboardEvent } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, MoreHorizontal16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { select, useStore } from '../store';
import type { RigShape, SceneBone, SceneLayer } from '../types';
import { Button, cx, IconButton, NumberInput, Slider } from '../ui/controls';
import { setBoneTool, useBoneTool } from './bonetool';
import { Prop } from './fields';
import { bend } from './rig';
import { askCatalog, edit, scene, SHAPE, shapeOf, shapesOf, theCatalog } from './scene';
import { SceneField, valueOf, type Owner } from './scenefields';
import { Head } from './SceneView';
import { layerName } from './scenewords';
import { Section, useSections, type Sections } from './sections';
import { peekAxis, SCULPT_SIZES } from './shapepointer';

const MOST = 16;  // shapes of a rig (common/include/animelogon/rig.h kMaxShapes)

/* --- what weighs a shape --- */
export const shapeBone = (layer: SceneLayer, shape: string): SceneBone =>
  layer.bones?.find(b => b.id === SHAPE + shape) ?? { id: SHAPE + shape, values: {}, sways: false, motions: [] };
// Its weight as a value of the panel, named after the shape where several are listed together.
export function shapeOwner(layer: SceneLayer, shape: RigShape, named = false): Owner {
  const b = shapeBone(layer, shape.id);
  return { layer, of: 'shape', ...(named ? { label: shape.name } : {}), bone: { id: `${layer.id}/${SHAPE}${shape.id}`, name: shape.name, values: b.values, motions: b.motions, before: '' } };
}
const weightOf = () => theCatalog()?.layers.shape?.find(a => a.name === 'weight');

// The shapes' weights among a layer's properties, where its rig has any.
export function ShapeWeights({ layer, sections }: { layer: SceneLayer; sections: Sections }) {
  const shapes = shapesOf(layer), a = weightOf();
  if (!shapes.length || !a) return null;
  return (
    <Section value="shapes" title={tr('bones.shapes')} sections={sections}>
      <div className="props scene-props">{shapes.map(s => <SceneField key={s.id} o={shapeOwner(layer, s, true)} a={a} />)}</div>
    </Section>
  );
}

/* --- while the bone tool shapes them --- */
export function ShapeView({ layer }: { layer: SceneLayer }) {
  useStore();
  askCatalog();
  const tool = useBoneTool(), sections = useSections('shapes', ['list', 'shape', 'brush']);
  const shapes = shapesOf(layer), shape = shapeOf(layer, tool.shape), a = weightOf();
  const brush = tool.shaping === 'push' || tool.shaping === 'smooth' || tool.shaping === 'restore';
  // With none selected, the first is meant.
  const first = shapes[0]?.id ?? null;
  useEffect(() => { if (!shape && first) setBoneTool({ shape: first }); }, [shape, first]);
  const add = async () => {
    const made = await bend(layer.id, [{ do: 'shapeAdd' }]);
    if (made.ok && made.made[0]) setBoneTool({ shape: made.made[0] });
  };
  return (
    <>
      <Head title={tr('bones.shapes')} path={[{ label: layerName(layer), go: () => select(layer.id) }]} />
      <Section value="list" title={tr('bones.shapes')} sections={sections}>
        {shapes.length > 0 && (
          <div className="shape-list" role="listbox" aria-label={tr('bones.shapes')}>
            {shapes.map(s => <ShapeRow key={s.id} layer={layer} shape={s} on={s.id === shape?.id} />)}
          </div>
        )}
        <Button size="sm" className="in-section" icon={<Add16Regular />} disabled={shapes.length >= MOST} onClick={() => void add()}>{tr('bones.shape.add')}</Button>
      </Section>
      {shape && a && (
        <Section value="shape" title={shape.name} sections={sections}>
          <div className="props scene-props"><SceneField o={shapeOwner(layer, shape)} a={a} /></div>
        </Section>
      )}
      {brush && <SculptSection layer={layer} sections={sections} />}
    </>
  );
}

function SculptSection({ layer, sections }: { layer: SceneLayer; sections: Sections }) {
  const tool = useBoneTool(), picture = scene()?.assets.find(x => x.id === layer.attributes.source);
  const long = Math.max(picture?.width ?? 1, picture?.height ?? 1, 1), wide = picture?.width ?? 1;
  const set = (change: Partial<typeof tool.sculpt>) => setBoneTool({ sculpt: { ...tool.sculpt, ...change } });
  const percent = (key: string, label: string, value: number, put: (v: number) => void, least = 0) => (
    <Prop id={key} label={label} summary={`${Math.round(value * 100)} %`}>
      <Slider id={key} label={label} min={least} max={1} step={0.01} value={value} onChange={put} onDone={() => {}} />
      <NumberInput label={label} value={Math.round(value * 100)} min={least * 100} max={100} step={1} digits={0} unit="%" onCommit={v => put(v / 100)} />
    </Prop>
  );
  return (
    <Section value="brush" title={tr('bones.brush')} sections={sections}>
      <div className="props">
        <Prop id="sculpt-size" label={tr('area.size')} summary={`${Math.round(tool.sculpt.size * long * 2)} px`}>
          <Slider id="sculpt-size" label={tr('area.size')} min={SCULPT_SIZES.least} max={SCULPT_SIZES.most} step={0.001} proportional value={tool.sculpt.size} onChange={size => set({ size })} onDone={() => {}} />
          <NumberInput label={tr('area.size')} value={Math.round(tool.sculpt.size * long * 2)} min={Math.ceil(SCULPT_SIZES.least * long * 2)} max={Math.floor(SCULPT_SIZES.most * long * 2)} step={1} digits={0} unit="px"
            onCommit={v => set({ size: v / long / 2 })} />
        </Prop>
        {percent('sculpt-softness', tr('area.softness'), tool.sculpt.softness, softness => set({ softness }))}
        {percent('sculpt-strength', tr('area.strength'), tool.sculpt.strength, strength => set({ strength }), 0.05)}
        {tool.symmetric && (
          <Prop id="sculpt-axis" label={tr('bones.shape.axis')} summary={`${Math.round(tool.axis * wide)} px`}>
            <Slider id="sculpt-axis" label={tr('bones.shape.axis')} min={0} max={1} step={0.001} value={tool.axis} onChange={axis => setBoneTool({ axis })} onDone={() => {}} />
            <NumberInput label={tr('bones.shape.axis')} value={Math.round(tool.axis * wide)} min={0} max={wide} step={1} digits={0} unit="px" onCommit={v => setBoneTool({ axis: Math.min(1, Math.max(0, v / wide)) })} />
          </Prop>
        )}
      </div>
    </Section>
  );
}

// A shape in the list: picked by a press, named by a double press or F2, and its menu.
function ShapeRow({ layer, shape, on }: { layer: SceneLayer; shape: RigShape; on: boolean }) {
  const tool = useBoneTool(), [naming, setNaming] = useState(false), a = weightOf();
  const weight = a ? Math.round(+valueOf(shapeOwner(layer, shape), a) * 100) : 0;
  const key = (e: ReactKeyboardEvent) => {
    if (e.key === 'F2') setNaming(true);
    else if (e.key === 'Delete') void removeShape(layer, shape.id);
    else return;
    e.preventDefault();
    e.stopPropagation();
  };
  return (
    <div className={cx('shape-row', on && 'on')} role="option" aria-selected={on}>
      {naming ? (
        <ShapeName layer={layer} shape={shape} done={() => setNaming(false)} />
      ) : (
        <button type="button" className="shape-name" data-own-keys onClick={() => setBoneTool({ shape: shape.id })} onDoubleClick={() => setNaming(true)} onKeyDown={key}>
          <span className="ellipsis">{shape.name}</span>
          <small className="shape-weight">{weight} %</small>
        </button>
      )}
      <Menu positioning={{ position: 'below', align: 'end', offset: 4 }} onOpenChange={(_, d) => { if (!d.open) peekAxis(false); }}>
        <MenuTrigger disableButtonEnhancement>
          <IconButton size="sm" quiet className="more" label={tr('layers.options', { name: shape.name })} icon={<MoreHorizontal16Regular />} />
        </MenuTrigger>
        <MenuPopover className="menu">
          <MenuList>
            <MenuItem secondaryContent="F2" onClick={() => setNaming(true)}>{tr('layers.rename')}</MenuItem>
            <MenuItem onClick={() => void duplicateShape(layer, shape)}>{tr('layers.duplicate')}</MenuItem>
            {/* About the line the symmetric brush mirrors about, which the stage shows while this is pointed at. */}
            <MenuItem onMouseEnter={() => peekAxis(true)} onMouseLeave={() => peekAxis(false)} onFocus={() => peekAxis(true)} onBlur={() => peekAxis(false)}
              onClick={() => { peekAxis(false); void bend(layer.id, [{ do: 'shapeMirror', shape: shape.id, axis: +tool.axis.toFixed(5) }]); }}>{tr('bones.shape.mirror')}</MenuItem>
            <MenuItem disabled={!shape.moves} onClick={() => void bend(layer.id, [{ do: 'shapeReset', shape: shape.id }])}>{tr('bones.shape.reset')}</MenuItem>
            <MenuDivider />
            <MenuItem secondaryContent="Delete" onClick={() => void removeShape(layer, shape.id)}>{tr('layers.delete')}</MenuItem>
          </MenuList>
        </MenuPopover>
      </Menu>
    </div>
  );
}

// Its name, typed in its row. An empty one gives it back the name it had by itself.
function ShapeName({ layer, shape, done }: { layer: SceneLayer; shape: RigShape; done: () => void }) {
  const [text, setText] = useState(shape.name);
  const over = useRef(false);
  const end = (keep: boolean) => {
    if (over.current) return;
    over.current = true;
    if (keep && text.trim() !== shape.name) void edit([{ do: 'rename', id: `${layer.attributes.rig}/${SHAPE}${shape.id}`, name: text.trim() }]);
    done();
  };
  return (
    <input className="name-box" autoFocus value={text} maxLength={64} spellCheck={false} aria-label={tr('layers.name')} data-own-keys onFocus={e => e.currentTarget.select()}
      onChange={e => setText(e.currentTarget.value)} onBlur={() => end(true)}
      onKeyDown={e => {
        if (e.key === 'Enter') end(true);
        else if (e.key === 'Escape') end(false);
        else return;
        e.preventDefault();
        e.stopPropagation();
      }} />
  );
}

async function duplicateShape(layer: SceneLayer, shape: RigShape) {
  const a = await bend(layer.id, [{ do: 'shapeDuplicate', shape: shape.id, name: tr('theme.copy_name', { name: shape.name }) }]);
  if (a.ok && a.made[0]) setBoneTool({ shape: a.made[0] });
}
// The one after it is selected then, or the one before.
async function removeShape(layer: SceneLayer, shape: string) {
  const list = shapesOf(layer), at = list.findIndex(s => s.id === shape), next = list[at + 1] ?? list[at - 1];
  const a = await bend(layer.id, [{ do: 'shapeRemove', shape }]);
  if (a.ok) setBoneTool({ shape: next?.id ?? null });
}
