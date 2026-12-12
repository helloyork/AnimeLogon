// The commands for what was pressed with the right button, in the list of layers or on the stage: a component, a
// layer of the project's picture, one of its effects, or several layers at once.
import { useMemo } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover } from '@fluentui/react-components';
import { t as tr } from '../i18n';
import { useStore, type Restack } from '../store';
import { ChainItems } from './BoneView';
import { boneNameKey } from './bonehand';
import { countOf } from './bonetree';
import { chainName } from './rig';
import { chainsOf, chosen, duplicateLayers, findLayer, groundOf, groupLayers, hidden, layerPlace, removeEffect, removeLayers, restackLayer, setEffect, showLayers, ungroupLayer } from './scene';
import { OrderItems } from './stacking';

export interface ItemAt {
  x: number;
  y: number;
  id: string;
  effect?: string;
  bone?: string;  // a chain of its bones
  at?: number;    // and one of those
}

const ORDER: [Restack, 'inspector.order.front' | 'inspector.order.forward' | 'inspector.order.backward' | 'inspector.order.back', string][] = [
  ['front', 'inspector.order.front', 'Ctrl+Shift+]'],
  ['forward', 'inspector.order.forward', 'Ctrl+]'],
  ['backward', 'inspector.order.backward', 'Ctrl+['],
  ['back', 'inspector.order.back', 'Ctrl+Shift+['],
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
  const effect = findLayer(at.id)?.layer.effects.find(e => e.id === at.effect);
  if (!effect) return null;
  const off = hidden(effect.params);
  return (
    <>
      <MenuItem onClick={() => setEffect(effect.id, { hidden: off ? null : true })}>{tr(off ? 'layers.show_it' : 'layers.hide_it')}</MenuItem>
      {onRename && <MenuItem secondaryContent="F2" onClick={() => onRename(effect.id)}>{tr('layers.rename')}</MenuItem>}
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

// A layer's commands, which are those of all the layers selected where it is one of them.
export function LayerItems({ id, onRename }: { id: string; onRename?: (id: string) => void }) {
  useStore();
  const layer = findLayer(id)?.layer;
  if (!layer) return null;
  const all = chosen().includes(id) ? chosen() : [id], one = all.length === 1, off = hidden(layer.attributes), ground = groundOf()?.id === id;
  return (
    <>
      <MenuItem onClick={() => showLayers(all, off)}>{tr(off ? 'layers.show_it' : 'layers.hide_it')}</MenuItem>
      {one && onRename && !ground && <MenuItem secondaryContent="F2" onClick={() => onRename(id)}>{tr('layers.rename')}</MenuItem>}
      <MenuItem secondaryContent="Ctrl+D" onClick={() => duplicateLayers(all)}>{tr('layers.duplicate')}</MenuItem>
      {!ground && <MenuItem secondaryContent="Ctrl+G" onClick={() => groupLayers(all)}>{tr('layers.group')}</MenuItem>}
      {one && layer.kind === 'group' && <MenuItem secondaryContent="Ctrl+Shift+G" onClick={() => ungroupLayer(id)}>{tr('layers.ungroup')}</MenuItem>}
      {one && !ground && (
        <>
          <MenuDivider />
          {ORDER.map(([how, label, keys]) => (
            <MenuItem key={how} disabled={layerPlace(id, how) === null} secondaryContent={keys} onClick={() => restackLayer(id, how)}>{tr(label)}</MenuItem>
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
