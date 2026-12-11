// "+" over the Editor's list: components, what makes the picture move, and layers. An effect goes on the layer
// selected, or on the background; the first one animates the picture by itself. What was added is selected, so
// that its values are beside the stage at once.
import { Menu, MenuGroup, MenuGroupHeader, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, PuzzlePiece16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { openDialog, select, startAdding, toast, useStore } from '../store';
import { takeArea } from './areatool';
import type { ProjectScene, SceneLayer } from '../types';
import { IconButton } from '../ui/controls';
import { behindFigure, CAMERA_MOVES, FALLING, MOTIONS, OTHER_PARTICLES, plain, type Ready } from './ready';
import { addPicture, askCatalog, CAMERA, canAnimate, change, effectPart, findLayer, nextId, scene, theCatalog } from './scene';
import { cameraIcon, effectIcon, fillIcon, particleIcon, pictureIcon } from './sceneicons';
import { effectName, layerName, particlesName } from './scenewords';

// The layer an effect goes on: the one selected, unless it is particles, which few effects do anything to; else
// the lowest.
function targetOf(s: ProjectScene, inst: string | null): SceneLayer {
  const at = findLayer(inst, s)?.layer;
  return at && at.kind !== 'particles' ? at : s.layers[0];
}

async function add(r: Ready, inst: string | null) {
  let made: ReturnType<Ready['make']> | null = null, on = '';
  const done = await change(async s => {
    const layer = targetOf(s, inst);
    on = layer.id;
    // What it looks for in the picture first.
    made = r.make(s, layer, r.look ? await r.look(s, layer) : undefined);
    return made.edits;
  });
  if (!done || !made) return;
  const { layer, effect } = made as ReturnType<Ready['make']>;
  if (layer) select(layer);
  else if (effect) select(on, effectPart(effect));
  // What does nothing until its area is painted: the brush is in hand, and it is said what to paint.
  if (effect && r.paints) {
    await takeArea('brush');
    toast(tr(r.paints));
  }
}
async function addCamera() {
  if (await change(CAMERA_MOVES)) select(CAMERA);
}
async function addFill() {
  // In the middle, with room round it: over the whole picture there would be nothing else to see.
  const done = await change(s => {
    const part = (n: number, of: number) => Math.round(n * of);
    return [{ do: 'add', kind: 'fill', color: '#FFFFFF' }, { do: 'set', id: nextId('fill', s), values: { x: part(0.35, s.width), y: part(0.35, s.height), width: part(0.3, s.width), height: part(0.3, s.height) } }];
  });
  if (done?.made[0]) select(done.made[0]);
}
async function addParticles(preset: string) {
  const values = OTHER_PARTICLES[preset];
  const done = await change(s => [{ do: 'add', kind: 'particles', preset, ...behindFigure(s) }, ...(values ? [{ do: 'set', id: nextId('particles', s), values }] : [])]);
  if (done?.made[0]) select(done.made[0]);
}

// What can be done to a layer, or with none to the whole picture.
export function MotionItems({ whole }: { whole?: boolean }) {
  const s = useStore(), now = scene(), inst = s.sel.inst;
  const layer = now && findLayer(inst) ? targetOf(now, inst) : null;
  const catalog = theCatalog(), moving = !!now?.camera.motions.length;
  const ready = new Set(MOTIONS.map(r => r.icon)), rest = (catalog?.effects ?? []).filter(e => !ready.has(e.type));
  const falls = new Set(FALLING.map(r => r.name)), others = Object.keys(catalog?.presets ?? {}).filter(p => !falls.has(p));
  return (
    <>
      <MenuGroup>
        <MenuGroupHeader>{layer ? tr('add.on_layer', { name: layerName(layer) }) : tr('add.motion')}</MenuGroupHeader>
        {MOTIONS.map(r => (
          <MenuItem key={r.name} icon={effectIcon(r.name)} onClick={() => add(r, inst)}>{tr(r.label)}</MenuItem>
        ))}
        {whole && <MenuItem icon={cameraIcon} disabled={moving} onClick={addCamera}>{tr('ready.camera')}</MenuItem>}
        <Menu>
          <MenuTrigger disableButtonEnhancement><MenuItem icon={<Add16Regular />}>{tr('add.more')}</MenuItem></MenuTrigger>
          <MenuPopover className="menu">
            <MenuList>
              {rest.map(e => (
                <MenuItem key={e.type} icon={effectIcon(e.type)} onClick={() => add(plain(e.type), inst)}>{effectName(e.type)}</MenuItem>
              ))}
            </MenuList>
          </MenuPopover>
        </Menu>
      </MenuGroup>
      {whole && (
        <MenuGroup>
          <MenuGroupHeader>{tr('add.falling')}</MenuGroupHeader>
          {FALLING.map(r => <MenuItem key={r.name} icon={particleIcon(r.name)} onClick={() => add(r, inst)}>{tr(r.label)}</MenuItem>)}
          {others.map(p => <MenuItem key={p} icon={particleIcon(p)} onClick={() => addParticles(p)}>{particlesName(p)}</MenuItem>)}
        </MenuGroup>
      )}
    </>
  );
}

export function AddMenu() {
  const s = useStore(), t = s.open!, full = t.room <= 0;
  return (
    <Menu positioning={{ position: 'below', align: 'end', offset: 4 }} onOpenChange={(_, d) => { if (d.open) askCatalog(); }}>
      <MenuTrigger disableButtonEnhancement>
        <IconButton size="sm" label={tr('layers.add')} icon={<Add16Regular />} />
      </MenuTrigger>
      <MenuPopover className="menu add-menu">
        <MenuList>
          <MenuGroup>
            <MenuGroupHeader>{tr('inspector.components')}</MenuGroupHeader>
            <MenuItem icon={<PuzzlePiece16Regular />} disabled={full} onClick={() => startAdding()}>{tr('layers.add_component')}</MenuItem>
            {t.layers.length > 0 && <MenuItem disabled={full} onClick={() => startAdding(true)}>{tr('layers.add_component_under')}</MenuItem>}
          </MenuGroup>
          {canAnimate() && <MotionItems whole />}
          <MenuGroup>
            <MenuGroupHeader>{tr('add.layers')}</MenuGroupHeader>
            {canAnimate() && <MenuItem icon={pictureIcon} onClick={async () => { const made = await addPicture(); if (made?.[0]) select(made[0]); }}>{tr('add.picture')}</MenuItem>}
            {canAnimate() && <MenuItem icon={fillIcon} onClick={addFill}>{tr('add.fill')}</MenuItem>}
            <MenuItem onClick={() => openDialog({ kind: 'wallpaper' })}>{tr('layers.change_background')}</MenuItem>
          </MenuGroup>
        </MenuList>
      </MenuPopover>
    </Menu>
  );
}

// The same, as a button under a layer's effects.
export function AddMotion() {
  return (
    <Menu positioning={{ position: 'below', align: 'start', offset: 4 }} onOpenChange={(_, d) => { if (d.open) askCatalog(); }}>
      <MenuTrigger disableButtonEnhancement>
        <button type="button" className="add-row"><Add16Regular />{tr('add.effect')}</button>
      </MenuTrigger>
      <MenuPopover className="menu add-menu"><MenuList><MotionItems /></MenuList></MenuPopover>
    </Menu>
  );
}
