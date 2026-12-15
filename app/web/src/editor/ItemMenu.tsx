// The commands for what was pressed with the right button, in the list of layers or on the stage: a component, a
// layer of the project's picture, one of its effects, or several layers at once.
import { useMemo } from 'react';
import { Menu, MenuDivider, MenuItem, MenuItemRadio, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { t as tr } from '../i18n';
import { useStore, type Restack } from '../store';
import type { SceneLayer } from '../types';
import { bonesFor, holdersFor } from './attaching';
import { ChainItems } from './BoneView';
import { boneNameKey } from './bonehand';
import { countOf } from './bonetree';
import { saveAsPreset } from './ownpresets';
import { chainName } from './rig';
import { attachLayers, chainsOf, chosen, duplicateLayers, findLayer, groundOf, groupLayers, hidden, layerPlace, outermost, removeEffect, removeLayers, restackLayer, scene, setEffect, showLayers, ungroupLayer } from './scene';
import { effectLabel, layerName } from './scenewords';
import { keyOf, type Shortcut } from './shortcuts';
import { OrderItems } from './stacking';

export interface ItemAt {
  x: number;
  y: number;
  id: string;
  effect?: string;
  bone?: string;  // a chain of its bones
  at?: number;    // and one of those
}

const ORDER: [Restack, 'inspector.order.front' | 'inspector.order.forward' | 'inspector.order.backward' | 'inspector.order.back', Shortcut][] = [
  ['front', 'inspector.order.front', 'layer.front'],
  ['forward', 'inspector.order.forward', 'layer.forward'],
  ['backward', 'inspector.order.backward', 'layer.backward'],
  ['back', 'inspector.order.back', 'layer.back'],
];

export function ItemMenu({ at, onClose, onRename }: { at: ItemAt | null; onClose: () => void; onRename?: (id: string) => void }) {
  const target = useMemo(() => (at ? { getBoundingClientRect: () => new DOMRect(at.x, at.y, 0, 0) } : null), [at]);
  return (
    <Menu open={!!at} onOpenChange={(_, d) => { if (!d.open) onClose(); }} positioning={{ target, position: 'below', align: 'start', offset: 2 }}>
      <MenuPopover className="menu">
        <MenuList>{at && (findLayer(at.id) ? at.effect ? <EffectItems at={at} onRename={onRename} /> : at.bone ? <BoneItems at={at} onRename={onRename} /> : <LayerItems id={at.id} onRename={onRename} /> : <OrderItems id={at.id} />)}</MenuList>
      </MenuPopover>
    </Menu>
  );
}

function EffectItems({ at, onRename }: { at: ItemAt; onRename?: (id: string) => void }) {
  const layer = findLayer(at.id)?.layer, effect = layer?.effects.find(e => e.id === at.effect);
  if (!layer || !effect) return null;
  const off = hidden(effect.params);
  return (
    <>
      <MenuItem onClick={() => setEffect(effect.id, { hidden: off ? null : true })}>{tr(off ? 'layers.show_it' : 'layers.hide_it')}</MenuItem>
      {onRename && <MenuItem secondaryContent="F2" onClick={() => onRename(effect.id)}>{tr('layers.rename')}</MenuItem>}
      <MenuItem onClick={() => saveAsPreset({ kind: 'effect', layer, effect }, effectLabel(layer, effect))}>{tr('preset.save')}</MenuItem>
      <MenuItem secondaryContent="Delete" onClick={() => removeEffect(effect.id)}>{tr('layers.delete')}</MenuItem>
    </>
  );
}

function BoneItems({ at, onRename }: { at: ItemAt; onRename?: (id: string) => void }) {
  const layer = findLayer(at.id)?.layer, chain = chainsOf(layer).find(c => c.id === at.bone);
  if (!layer || !chain) return null;
  const one = at.at !== undefined && countOf(chain) > 1 ? { chain: chain.id, at: at.at } : null;
  return <ChainItems layer={layer} chain={chain} bone={one} onRename={onRename && (() => onRename(one ? boneNameKey(layer, one) : chainName(layer, chain.id)))} />;
}

// What layers can be attached to: each layer with bones, its mesh or one of those; and what takes them off it.
function AttachItems({ ids }: { ids: string[] }) {
  const s = scene();
  if (!s) return null;
  const holders = holdersFor(s, ids), now = ids.map(id => findLayer(id, s)?.layer.attributes.attach ?? '');
  const list = (on: SceneLayer) => (
    <MenuList>
      <MenuItemRadio name="to" value={on.id}>{tr('bones.mesh')}</MenuItemRadio>
      <MenuDivider />
      {bonesFor(on, s).map(b => <MenuItemRadio key={b.id} name="to" value={`${on.id}/${b.id}`}>{b.name}</MenuItemRadio>)}
    </MenuList>
  );
  const checked = { checkedValues: { to: now.every(x => x === now[0]) ? [now[0]] : [] }, onCheckedValueChange: (_: unknown, d: { checkedItems: string[] }) => { if (d.checkedItems[0]) void attachLayers(ids, d.checkedItems[0]); } };
  if (!holders.length && !now.some(Boolean)) return null;
  return (
    <>
      <MenuDivider />
      {holders.length === 1 && (
        <Menu {...checked}>
          <MenuTrigger disableButtonEnhancement><MenuItem>{tr('layers.attach_to', { name: layerName(holders[0]) })}</MenuItem></MenuTrigger>
          <MenuPopover className="menu bones-menu">{list(holders[0])}</MenuPopover>
        </Menu>
      )}
      {holders.length > 1 && (
        <Menu>
          <MenuTrigger disableButtonEnhancement><MenuItem>{tr('layers.attach')}</MenuItem></MenuTrigger>
          <MenuPopover className="menu bones-menu">
            <MenuList>
              {holders.map(on => (
                <Menu key={on.id} {...checked}>
                  <MenuTrigger disableButtonEnhancement><MenuItem>{layerName(on)}</MenuItem></MenuTrigger>
                  <MenuPopover className="menu bones-menu">{list(on)}</MenuPopover>
                </Menu>
              ))}
            </MenuList>
          </MenuPopover>
        </Menu>
      )}
      {now.some(Boolean) && <MenuItem onClick={() => attachLayers(ids, null)}>{tr('layers.detach')}</MenuItem>}
    </>
  );
}

// A layer's commands, which are those of all the layers selected where it is one of them.
export function LayerItems({ id, onRename }: { id: string; onRename?: (id: string) => void }) {
  useStore();
  const layer = findLayer(id)?.layer;
  if (!layer) return null;
  const all = chosen().includes(id) ? chosen() : [id], one = all.length === 1, off = hidden(layer.attributes), ground = groundOf()?.id === id;
  return (
    <>
      <MenuItem secondaryContent={keyOf('layer.hide')} onClick={() => showLayers(all, off)}>{tr(off ? 'layers.show_it' : 'layers.hide_it')}</MenuItem>
      {one && onRename && !ground && <MenuItem secondaryContent="F2" onClick={() => onRename(id)}>{tr('layers.rename')}</MenuItem>}
      <MenuItem secondaryContent={keyOf('layer.duplicate')} onClick={() => duplicateLayers(all)}>{tr('layers.duplicate')}</MenuItem>
      {!ground && <MenuItem secondaryContent={keyOf('layer.group')} onClick={() => groupLayers(all)}>{tr('layers.group')}</MenuItem>}
      {one && layer.kind === 'particles' && <MenuItem onClick={() => saveAsPreset({ kind: 'particles', layer }, layerName(layer))}>{tr('preset.save')}</MenuItem>}
      {one && layer.kind === 'group' && <MenuItem secondaryContent={keyOf('layer.ungroup')} onClick={() => ungroupLayer(id)}>{tr('layers.ungroup')}</MenuItem>}
      {!ground && <AttachItems ids={outermost(all)} />}
      {one && !ground && (
        <>
          <MenuDivider />
          {ORDER.map(([how, label, keys]) => (
            <MenuItem key={how} disabled={layerPlace(id, how) === null} secondaryContent={keyOf(keys)} onClick={() => restackLayer(id, how)}>{tr(label)}</MenuItem>
          ))}
        </>
      )}
      {!ground && (
        <>
          <MenuDivider />
          <MenuItem secondaryContent="Delete" onClick={() => removeLayers(all)}>{tr('layers.delete')}</MenuItem>
        </>
      )}
    </>
  );
}
