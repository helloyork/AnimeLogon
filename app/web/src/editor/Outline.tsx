// Everything a theme's lock screen is made of, top first: its components and the layers cut out of its
// wallpaper in the order they are drawn, over the background: the first section of the first window's panel.
// The rows are dragged to another place by their grips (stacking.tsx); where each may go is the native side's
// to say. The Editor's list is LayerList.tsx.
import { useState, type ReactNode } from 'react';
import {
  Add16Regular,
  Battery1016Regular,
  Clock16Regular,
  CopyArrowRight16Regular,
  DeviceEq16Regular,
  LayerDiagonal16Regular,
  MusicNote216Regular,
  PuzzlePiece16Regular,
  ReOrderDotsVertical16Regular,
  Timer16Regular,
} from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { ORIGIN, wallpaperUrl } from '../native';
import { edit } from '../preview';
import { getState, kindName, openDialog, select, setState, startAdding, useStore } from '../store';
import type { Instance, ThemeLayer } from '../types';
import { Button, cx, Switch } from '../ui/controls';
import { Says } from './sections';
import { OrderMenu, useReorder, type MenuAt, type Reorder } from './stacking';
import { ChangeWallpaper } from './wallpaper';

const BUILT_IN_ICONS: Record<string, ReactNode> = {
  clock: <Clock16Regular />,
  battery: <Battery1016Regular />,
  media: <MusicNote216Regular />,
  countdown: <Timer16Regular />,
  spectrum: <DeviceEq16Regular />,
  spectrum_ring: <DeviceEq16Regular />,
};
export const iconOf = (i: Instance) => (i.builtIn && BUILT_IN_ICONS[i.ref]) || <PuzzlePiece16Regular />;

// A layer's part of the wallpaper, the rest of it dimmed. Both are shown cut to the box's shape in the
// same way, the shape having the wallpaper's proportions. One of a scene's moves and has no shape to show.
export function ShapePicture({ layer, height, className }: { layer: ThemeLayer; height: number; className?: string }) {
  const src = wallpaperUrl(useStore().open!.wallpaper.ref), shape = `url("${ORIGIN + layer.picture}?h=${height}")`;
  if (!layer.picture) return <span className="layer-pic plain" aria-hidden="true"><LayerDiagonal16Regular /></span>;
  return (
    <span className={cx('layer-pic', className)} aria-hidden="true">
      <img src={src} alt="" draggable={false} />
      <img src={src} alt="" draggable={false} style={{ maskImage: shape }} />
    </span>
  );
}

// What the pointer is over in the list is marked on the stage, and the other way round.
function hoverOn(id: string, on: boolean) {
  const { hover } = getState();
  if (on) setState({ hover: { inst: id, pk: null } });
  else if (hover?.inst === id) setState({ hover: null });
}

/* --- the rows --- */
function Rows({ r }: { r: Reorder }) {
  const s = useStore();
  const t = s.open!;
  const [menu, setMenu] = useState<MenuAt | null>(null);
  const instances = new Map(t.instances.map(i => [i.id, i])), layers = new Map(t.layers.map(l => [l.id, l]));
  return (
    <>
      <div ref={r.list} className={cx('list', 'stack', r.dragging && 'reordering')} role="list" aria-label={tr('outline.title')}>
        {r.rows.map(id => {
          const i = instances.get(id), l = layers.get(id);
          const name = i?.label ?? l?.name;
          if (name === undefined) return null;
          const moved = r.shift(id), on = s.sel.inst === id;
          const grip = (
            <button type="button" className={l ? 'lgrip' : 'ic grip'} aria-label={tr('inspector.order.grip', { name })} title={tr('inspector.order.grip.tip')}
              onPointerDown={e => r.grab(e, id)} onKeyDown={e => r.key(e, id)} onClick={() => r.clicked() && select(id)}>
              {i && <span className="glyph">{iconOf(i)}</span>}
              <ReOrderDotsVertical16Regular className="dots" />
            </button>
          );
          return (
            <div key={id} role="listitem" data-row={id}
              className={cx('item', l && 'layer-row', on && 'on', i && !i.visible && 'hidden', s.hover?.inst === id && 'hover', moved.lifted && 'lifted')}
              style={moved.transform ? { transform: moved.transform } : undefined}
              onPointerEnter={() => !r.dragging && hoverOn(id, true)} onPointerLeave={() => !r.dragging && hoverOn(id, false)}
              onContextMenu={e => { e.preventDefault(); setMenu({ x: e.clientX, y: e.clientY, id }); }}>
              <Says text={i && !i.visible ? null : name} />
              {i && grip}
              <button type="button" className="go" aria-current={on || undefined} onClick={() => select(l && on ? null : id)}>
                {l && <ShapePicture layer={l} height={72} />}
                <span className="tx">
                  <span className="ellipsis">{name}</span>
                  {/* Of a component, only that its file is missing. */}
                  {(l || i?.missing) && <small className="ellipsis">{!l ? tr('inspector.missing') : t.wallpaper.kind === 'plugin' ? kindName('plugin') : tr('outline.authors')}</small>}
                </span>
              </button>
              {i && <Switch checked={i.visible} label={tr('inspector.show_named', { name })} onChange={on => edit('visible', { instance: id, on })} />}
              {l && grip}
            </div>
          );
        })}
      </div>
      {/* A layer held back by the next one, which it never passes. */}
      <div role="status" className={cx('stop-tip', !r.stop && 'sr')} style={r.stop ? r.stop.at : undefined}>
        {r.stop && tr('outline.stop', { name: layers.get(r.stop.layer)?.name ?? '' })}
      </div>
      {r.stop?.line && <span className="stop-line" style={r.stop.line} aria-hidden="true" />}
      <OrderMenu at={menu} onClose={() => setMenu(null)} />
    </>
  );
}

// Adding one: above the topmost layer, and where there are layers also under the lowest, over the
// background. Without layers one place is enough, under the components.
function AddRow({ under }: { under: boolean }) {
  const t = useStore().open!;
  return (
    <button type="button" className="add-row" disabled={t.room <= 0} onClick={() => startAdding(under)}
      aria-label={under ? tr('outline.add_under') : undefined} title={under ? tr('outline.add_under') : undefined}>
      <Add16Regular />{tr('inspector.add')}
    </button>
  );
}

export function Outline() {
  const s = useStore();
  const t = s.open!, wp = t.wallpaper, layered = t.layers.length > 0;
  const r = useReorder(t.stack);
  return (
    <div className={cx('outline', layered && 'layered')}>
      {layered && <AddRow under={false} />}
      <Rows r={r} />
      <AddRow under={layered} />
      <div className="item ground">
        <img className="pic" src={wallpaperUrl(wp.ref)} alt="" draggable={false} />
        <span className="tx" title={wp.name}>
          <span className="ellipsis">{tr('outline.background')}</span>
          <small className="ellipsis">{kindName(wp.kind) || wp.name}</small>
        </span>
        <ChangeWallpaper />
      </div>
      {t.room <= 0 && <p className="inote">{tr('inspector.full')}</p>}
      {/* The same components on other themes, which keep their own wallpapers. Once: they do not follow
          later edits. */}
      {s.lib!.themes.some(x => x.id !== t.id) && (
        <Button size="sm" variant="ghost" className="outline-copy" icon={<CopyArrowRight16Regular />} disabled={!t.instances.length} onClick={() => openDialog({ kind: 'copyComponents' })}>
          {tr('inspector.copy_components')}
        </Button>
      )}
    </div>
  );
}
