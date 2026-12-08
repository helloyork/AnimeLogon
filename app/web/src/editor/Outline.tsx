// Everything a theme's lock screen is made of, top first: its components and the layers cut out of its
// wallpaper in the order they are drawn, over the background. In the first window it is the first section
// of the panel (Outline); in the Editor a column of its own that is always there (Layers). Both are the
// same rows, which are dragged to another place by their grips (stacking.tsx); where each may go is the
// native side's to say.
import { useEffect, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type ReactNode } from 'react';
import { Menu, MenuGroup, MenuGroupHeader, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import {
  Add16Regular,
  Battery1016Regular,
  Clock16Regular,
  CopyArrowRight16Regular,
  DeviceEq16Regular,
  Eye16Regular,
  EyeOff16Regular,
  Image16Regular,
  MusicNote216Regular,
  PuzzlePiece16Regular,
  ReOrderDotsVertical16Regular,
  Settings16Regular,
  Timer16Regular,
} from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { EDITOR, ORIGIN, wallpaperUrl } from '../native';
import { edit } from '../preview';
import { getState, kindName, openDialog, select, setState, startAdding, THEME_SETTINGS, useStore } from '../store';
import type { Instance, ThemeLayer } from '../types';
import { Button, cx, IconButton, Switch } from '../ui/controls';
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
const iconOf = (i: Instance) => (i.builtIn && BUILT_IN_ICONS[i.ref]) || <PuzzlePiece16Regular />;

// A layer's part of the wallpaper, the rest of it dimmed. Both are shown cut to the box's shape in the
// same way, the shape having the wallpaper's proportions.
export function LayerPicture({ layer, height, className }: { layer: ThemeLayer; height: number; className?: string }) {
  const src = wallpaperUrl(useStore().open!.wallpaper.ref), shape = `url("${ORIGIN + layer.picture}?h=${height}")`;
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
      <div ref={r.list} className={cx('list', 'stack', EDITOR && 'plain', r.dragging && 'reordering')} role="list"
        aria-label={tr(EDITOR ? 'layers.title' : 'outline.title')} onKeyDown={EDITOR ? rowKeys : undefined}>
        {r.rows.map(id => {
          const i = instances.get(id), l = layers.get(id);
          const name = i?.label ?? l?.name;
          if (name === undefined) return null;
          const moved = r.shift(id), on = s.sel.inst === id;
          const grip = (
            <button type="button" className={cx(l && !EDITOR ? 'lgrip' : 'ic grip')} aria-label={tr('inspector.order.grip', { name })} title={tr('inspector.order.grip.tip')}
              onPointerDown={e => r.grab(e, id)} onKeyDown={e => r.key(e, id)} onClick={() => r.clicked() && select(id)}>
              {(i || EDITOR) && <span className="glyph">{i ? iconOf(i) : <LayerPicture layer={l!} height={56} />}</span>}
              <ReOrderDotsVertical16Regular className="dots" />
            </button>
          );
          return (
            <div key={id} role="listitem" data-row={id}
              className={cx('item', l && 'layer-row', on && 'on', i && !i.visible && 'hidden', s.hover?.inst === id && 'hover', moved.lifted && 'lifted')}
              style={moved.transform ? { transform: moved.transform } : undefined}
              onPointerEnter={() => !r.dragging && hoverOn(id, true)} onPointerLeave={() => !r.dragging && hoverOn(id, false)}
              onContextMenu={e => { e.preventDefault(); setMenu({ x: e.clientX, y: e.clientY, id }); }}>
              {!EDITOR && <Says text={i && !i.visible ? null : name} />}
              {(i || EDITOR) && grip}
              <button type="button" className="go" aria-current={on || undefined} onClick={() => select(!EDITOR && l && on ? null : id)}>
                {l && !EDITOR && <LayerPicture layer={l} height={72} />}
                <span className="tx">
                  <span className="ellipsis">{name}</span>
                  {/* Of a component, only that its file is missing. */}
                  {(l || i?.missing) && <small className="ellipsis">{tr(l ? (EDITOR ? 'outline.layer' : 'outline.authors') : 'inspector.missing')}</small>}
                </span>
              </button>
              {i && (EDITOR
                // The same switch, drawn as an eye: it is called the same.
                ? <IconButton size="sm" quiet className="eye" role="switch" aria-checked={i.visible} label={tr('inspector.show_named', { name })} tip={tr(i.visible ? 'layers.hide' : 'layers.show', { name })}
                    icon={i.visible ? <Eye16Regular /> : <EyeOff16Regular />} onClick={() => edit('visible', { instance: id, on: !i.visible })} />
                : <Switch checked={i.visible} label={tr('inspector.show_named', { name })} onChange={on => edit('visible', { instance: id, on })} />)}
              {l && !EDITOR && grip}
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

// The arrow keys go from row to row of the Editor's list, which selects them; on a grip they move the row.
function rowKeys(e: ReactKeyboardEvent<HTMLElement>) {
  const step = e.key === 'ArrowDown' ? 1 : e.key === 'ArrowUp' ? -1 : 0;
  const from = e.target as HTMLElement;
  if (!step || e.ctrlKey || e.altKey || !from.matches('.go')) return;
  const rows = [...(from.closest('.layers')?.querySelectorAll<HTMLElement>('.go') ?? [])], next = rows[rows.indexOf(from) + step];
  e.preventDefault();
  e.stopPropagation();
  next?.focus();
  next?.click();
}

/* --- the first window --- */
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

/* --- the Editor --- */
export function Layers() {
  const s = useStore();
  const t = s.open!, full = t.room <= 0;
  const r = useReorder(t.stack);
  const ground = !s.sel.inst || s.sel.inst === 'wallpaper', theme = s.sel.inst === THEME_SETTINGS;
  // What is selected on the stage comes into view in the list.
  const column = useRef<HTMLElement>(null);
  useEffect(() => {
    column.current?.querySelector('.item.on')?.scrollIntoView({ block: 'nearest' });
  }, [s.sel.inst]);
  return (
    <section ref={column} className="layers" aria-label={tr('layers.title')}>
      <div className="layers-head">
        <h2 className="ititle">{tr('layers.title')}</h2>
        <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
          <MenuTrigger disableButtonEnhancement>
            <IconButton size="sm" label={tr('layers.add')} icon={<Add16Regular />} />
          </MenuTrigger>
          <MenuPopover className="menu">
            <MenuList>
              <MenuGroup>
                <MenuGroupHeader>{tr('inspector.components')}</MenuGroupHeader>
                <MenuItem icon={<PuzzlePiece16Regular />} disabled={full} onClick={() => startAdding()}>{tr('layers.add_component')}</MenuItem>
                {t.layers.length > 0 && <MenuItem disabled={full} onClick={() => startAdding(true)}>{tr('layers.add_component_under')}</MenuItem>}
              </MenuGroup>
              <MenuGroup>
                <MenuGroupHeader>{tr('outline.background')}</MenuGroupHeader>
                <MenuItem icon={<Image16Regular />} onClick={() => openDialog({ kind: 'wallpaper' })}>{tr('layers.change_background')}</MenuItem>
              </MenuGroup>
            </MenuList>
          </MenuPopover>
        </Menu>
      </div>
      <div className="layers-list" data-scrolls>
        <Rows r={r} />
        <div className={cx('item', 'ground', ground && 'on')} onKeyDown={rowKeys}>
          <button type="button" className="go" aria-current={ground || undefined} onClick={() => select(null)}>
            <span className="ic"><img src={wallpaperUrl(t.wallpaper.ref)} alt="" draggable={false} /></span>
            <span className="tx"><span className="ellipsis">{tr('outline.background')}</span></span>
          </button>
        </div>
        {full && <p className="inote">{tr('inspector.full')}</p>}
      </div>
      <div className={cx('item', 'layers-foot', theme && 'on')} onKeyDown={rowKeys}>
        <button type="button" className="go" aria-current={theme || undefined} onClick={() => select(THEME_SETTINGS)}>
          <span className="ic"><Settings16Regular /></span>
          <span className="tx"><span className="ellipsis">{tr('layers.theme')}</span></span>
        </button>
      </div>
    </section>
  );
}
