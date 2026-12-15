// "+" over the Editor's list: components, effects (the effect browser, EffectBrowser.tsx), what falls, and layers. An
// effect goes on the layer selected, or on the background; the first one animates the picture by itself. What was
// added is selected, so that its values are beside the stage at once.
import { Menu, MenuGroup, MenuGroupHeader, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, PuzzlePiece16Regular, Sparkle16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { openDialog, select, startAdding, startBrowsing, toast, useStore } from '../store';
import { takeArea } from './areatool';
import type { ProjectScene, SceneLayer } from '../types';
import { IconButton } from '../ui/controls';
import { behindFigure, CAMERA_MOVES, FALLING, OTHER_PARTICLES, type Adds } from './ready';
import { addPicture, askCatalog, CAMERA, canAnimate, change, effectPart, nextId, scene, theCatalog } from './scene';
import { effectTarget } from './selection';
import { cameraIcon, fillIcon, particleIcon, pictureIcon } from './sceneicons';
import { layerName, particlesName } from './scenewords';

// The layer an effect goes on (selection.ts).
export const targetOf = (s: ProjectScene, inst: string | null): SceneLayer => effectTarget(inst, s);

// The id of the effect it has made comes back, where it was one.
export async function add(r: Adds, inst: string | null, how: Parameters<typeof change>[1] = {}): Promise<string | undefined> {
  let made: ReturnType<Adds['make']> | null = null, on = '';
  const done = await change(async s => {
    const layer = targetOf(s, inst);
    on = layer.id;
    // What it looks for in the picture first.
    made = r.make(s, layer, r.look ? await r.look(s, layer) : undefined);
    return made.edits;
  }, how);
  if (!done || !made) return undefined;
  const { layer, effect } = made as ReturnType<Adds['make']>;
  if (layer) select(layer);
  else if (effect) select(on, effectPart(effect));
  // What does nothing until its area is painted: the brush is in hand, and it is said what to paint.
  if (effect && r.paints) {
    await takeArea('brush');
    toast(tr(r.paints));
  }
  return effect;
}
export async function addCamera() {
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
export async function addParticles(preset: string) {
  const values = OTHER_PARTICLES[preset];
  const done = await change(s => [{ do: 'add', kind: 'particles', preset, ...behindFigure(s) }, ...(values ? [{ do: 'set', id: nextId('particles', s), values }] : [])]);
  if (done?.made[0]) select(done.made[0]);
}

// What can be done to a layer, or with none to the whole picture.
export function MotionItems({ whole }: { whole?: boolean }) {
  const s = useStore(), now = scene(), inst = s.sel.inst;
  // Named whatever is selected: an effect goes on some layer. A picture that is not yet a scene is the background.
  const layer = now ? targetOf(now, inst) : null;
  const catalog = theCatalog(), moving = !!now?.camera.motions.length;
  const falls = new Set(FALLING.map(r => r.name)), others = Object.keys(catalog?.presets ?? {}).filter(p => !falls.has(p));
  return (
    <>
      <MenuGroup>
        <MenuGroupHeader>{tr('add.on_layer', { name: layer ? layerName(layer) : tr('outline.background') })}</MenuGroupHeader>
        <MenuItem icon={<Sparkle16Regular />} onClick={() => startBrowsing()}>{tr('fx.browse')}</MenuItem>
        {whole && <MenuItem icon={cameraIcon} disabled={moving} onClick={addCamera}>{tr('ready.camera')}</MenuItem>}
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

// Under a layer's effects: the effect browser.
export function AddMotion() {
  return <button type="button" className="add-row" onClick={() => startBrowsing()}><Add16Regular />{tr('add.effect')}</button>;
}
