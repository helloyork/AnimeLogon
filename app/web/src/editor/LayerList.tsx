// The Editor's list of everything that is drawn, top first (layerrows.ts): the components, and among them the
// layers of the project's picture with their bones, or those cut out of the wallpaper, the background last. A
// layer's effects are in the right column; its row says how many it has, and is selected while one of them is. A tree
// with one stop for the keyboard: the arrows go from row to row and fold, F2 renames, Delete deletes. A row
// is dragged to another place, which a line shows; several layers are selected with Ctrl and Shift.
import { memo, useEffect, useMemo, useRef, useState, type CSSProperties, type KeyboardEvent as ReactKeyboardEvent, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent, type ReactNode, type RefObject } from 'react';
import { ChevronDown12Regular, ChevronRight12Regular, Eye16Regular, EyeOff16Regular, Link12Regular, People16Regular, Settings16Regular } from '@fluentui/react-icons';
import { t as tr, tn } from '../i18n';
import { wallpaperUrl } from '../native';
import { edit as editTheme } from '../preview';
import { getState, instOf, layerOf, moveTo, select, setState, stackItem, THEME_SETTINGS, useStore } from '../store';
import type { SceneLayer } from '../types';
import { cx, IconButton } from '../ui/controls';
import { AddMenu } from './AddMenu';
import { attachedName } from './attaching';
import { openExposed } from './exposed';
import { MAX_SETTINGS } from './ExposedList';
import { ItemMenu, type ItemAt } from './ItemMenu';
import { dropLayers, GROUND, layerRows, past, type Box, type Drop, type Row } from './layerrows';
import { iconOf, ShapePicture } from './Outline';
import { boneNameKey } from './bonehand';
import { useBoneTool } from './bonetool';
import { boneLabel, countOf } from './bonetree';
import { pickBone, posedBone } from './posing';
import { chainName } from './rig';
import { bonePart, CAMERA, chainPart, chainsOf, chosen, edit, effectPart, findLayer, groundOf, hidden, moveLayers, sceneLayer, showLayers } from './scene';
import { boneIcon, cameraIcon, LayerPicture } from './sceneicons';
import { layerName } from './scenewords';
import { placeOf, rowAt, target } from './stackrows';

// Which layers are folded, for as long as the window is open.
const folded = new Set<string>();

interface Over { line: number; depth: number; into?: string }
interface Held { key: string; x: number; y: number; label: string }

const STEP = 16;  // how far a level is set in

export function LayerList() {
  const s = useStore();
  const t = s.open!, scene = s.project?.scene ?? null;
  const [turns, setTurns] = useState(0);
  // The chain that is posed lists its bones, and the one picked is selected in it.
  const tool = useBoneTool(), chain = chainPart(s.sel.part), posed = tool.on && tool.mode === 'pose' && chain ? `${s.sel.inst}/${chain}` : '', picked = posed ? posedBone()?.bone.at : undefined;
  const rows = useMemo(() => layerRows(t.stack, scene, folded, posed), [t.stack, scene, turns, posed]);
  const listed = rows.some(r => r.n !== undefined);
  const list = useRef<HTMLDivElement>(null);
  const [menu, setMenu] = useState<ItemAt | null>(null);
  const [naming, setNaming] = useState('');
  const [over, setOver] = useState<Over | null>(null);
  const [held, setHeld] = useState<Held | null>(null);
  const [stop, setStop] = useState<{ name: string; at: CSSProperties } | null>(null);

  const fold = (id: string, on: boolean) => {
    if (on) folded.add(id);
    else folded.delete(id);
    setTurns(n => n + 1);
  };

  // A layer, or the background, is on while one of its effects is too: they are in the right column.
  const ofEffect = !!s.sel.part?.startsWith(effectPart(''));
  const ground = !s.sel.inst || s.sel.inst === 'wallpaper' || (ofEffect && s.sel.inst === groundOf(scene)?.id), theme = s.sel.inst === THEME_SETTINGS, camera = s.sel.inst === CAMERA;
  const isOn = (r: Row) => (r.kind === 'ground' ? ground : partOf(r) ? s.sel.inst === r.id && s.sel.part === partOf(r) && (listed ? r.n === picked : true)
    : r.kind === 'layer' ? (!s.sel.part || ofEffect) && (s.sel.inst === r.id || s.also.includes(r.id)) : s.sel.inst === r.id);
  const current = camera ? CAMERA : theme ? THEME_SETTINGS : rows.find(isOn)?.key ?? GROUND;
  const keys = [...rows.map(r => r.key), ...(scene?.camera.motions.length ? [CAMERA] : []), THEME_SETTINGS];

  // What is selected on the stage is in sight in the list: unfolded, and scrolled to.
  const { inst, part } = s.sel;
  useEffect(() => {
    const at = findLayer(inst), shut = at && [...at.groups, ...(part ? [at.layer] : [])].filter(g => folded.has(g.id));
    if (shut?.length) {
      shut.forEach(g => folded.delete(g.id));
      setTurns(n => n + 1);
    }
  }, [inst, part]);
  useEffect(() => {
    column.current?.querySelector('.lrow.on')?.scrollIntoView({ block: 'nearest' });
  }, [inst, part, rows.length]);
  const column = useRef<HTMLElement>(null);

  // A row picked: alone, or with Ctrl and Shift beside the layers picked already.
  const pick = (key: string, e?: { ctrlKey: boolean; shiftKey: boolean; metaKey?: boolean }) => {
    if (key === CAMERA || key === THEME_SETTINGS) return select(key);
    const r = rows.find(x => x.key === key);
    if (!r) return;
    if (r.kind === 'ground') return select(null);
    if (r.n !== undefined) return pickBone(r.id, { chain: r.bone!, at: r.n });
    if (partOf(r)) return select(r.id, partOf(r));
    const now = chosen().filter(id => id !== scene?.layers[0]?.id || !ground);
    if (r.kind === 'layer' && now.length && (e?.ctrlKey || e?.metaKey)) {
      const rest = now.includes(r.id) ? now.filter(id => id !== r.id) : [...now, r.id];
      return select(rest[0] ?? null, null, rest.slice(1));
    }
    if (r.kind === 'layer' && now.length && e?.shiftKey) {
      const among = rows.filter(x => x.kind === 'layer').map(x => x.id), a = among.indexOf(now[0]), b = among.indexOf(r.id);
      const run = among.slice(Math.min(a, b), Math.max(a, b) + 1);
      return select(now[0], null, run.filter(id => id !== now[0]));
    }
    select(r.id);
  };

  /* --- dragging a row --- */
  const dragged = useRef(false);
  const grab = (e: ReactPointerEvent<HTMLElement>, r: Row) => {
    if (e.button !== 0 || r.kind === 'ground' || r.kind === 'bone' || (e.target as HTMLElement).closest('button, input')) return;
    const box = list.current!, scroller = box.closest<HTMLElement>('[data-scrolls]')!;
    const y0 = e.clientY, scroll0 = scroller.scrollTop;
    let boxes: Box[] = [], left = 0, width = 0, moving = false, x = e.clientX, y = y0, frame = 0;
    let act: (() => void) | null = null;
    const ids = r.kind === 'layer' && chosen().includes(r.id) ? chosen() : [r.id];
    const label = r.kind === 'layer' && ids.length > 1 ? tr('layers.several', { n: ids.length }) : nameOf(r);
    const update = () => {
      const at = y + scroller.scrollTop - scroll0;
      setHeld({ key: r.key, x, y, label });
      act = null;
      let shown: Over | null = null, held: typeof stop = null;
      if (r.kind === 'layer') {
        const to: Drop | null = dropLayers(rows, boxes, ids, at, Math.floor((x - left - 12) / STEP));
        if (to) {
          shown = to;
          act = () => moveLayers(ids, to.parent, to.at, to.over);
        }
      } else {
        // The theme's stack, where the native side says how far each may go (stackrows.ts).
        const mine = rows.map((row, i) => ({ row, i })).filter(n => n.row.depth === 0 && stackItem(n.row.id)), items = mine.map(n => stackItem(n.row.id)!);
        const from = mine.findIndex(n => n.row.key === r.key), { row, stop: by } = target(items, from, rowAt(mine.map(n => boxes[n.i]), from, at));
        if (by) held = { name: layerOf(by)?.name ?? '', at: { top: y - 14, left: left + width + 12 } };
        if (row !== from) {
          shown = { line: row > from ? (mine[row + 1]?.i ?? past(rows, mine[row].i)) : mine[row].i, depth: 0 };
          act = () => moveTo(r.id, placeOf(row, items.length));
        }
      }
      setOver(shown);
      setStop(held);
    };
    const scroll = () => {
      const v = scroller.getBoundingClientRect(), zone = 28, by = y < v.top + zone ? y - v.top - zone : y > v.bottom - zone ? y - v.bottom + zone : 0;
      if (by) {
        scroller.scrollTop += by / 3;
        update();
      }
      frame = requestAnimationFrame(scroll);
    };
    const move = (ev: PointerEvent) => {
      x = ev.clientX;
      y = ev.clientY;
      if (!moving) {
        if (Math.hypot(x - e.clientX, y - y0) < 4) return;
        moving = true;
        const all = [...box.querySelectorAll<HTMLElement>('[data-row]')].map(el => el.getBoundingClientRect());
        boxes = all.map(b => ({ top: b.top, height: b.height }));
        left = all[0].left;
        width = all[0].width;
        setState({ hover: null });
        frame = requestAnimationFrame(scroll);
      }
      update();
    };
    const end = (ev: PointerEvent | KeyboardEvent) => {
      if (ev instanceof KeyboardEvent && ev.key !== 'Escape') return;
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', end);
      window.removeEventListener('pointercancel', end);
      window.removeEventListener('keydown', end, true);
      cancelAnimationFrame(frame);
      setHeld(null);
      setOver(null);
      setStop(null);
      if (!moving) return;
      ev.stopPropagation();
      // The click that follows the release picks nothing.
      dragged.current = true;
      window.setTimeout(() => { dragged.current = false; }, 0);
      if (ev.type === 'pointerup') act?.();
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', end);
    window.addEventListener('pointercancel', end);
    window.addEventListener('keydown', end, true);
  };
  const click = (e: ReactMouseEvent, key: string) => { if (!dragged.current) pick(key, e); };

  /* --- the keyboard --- */
  const focusRow = (key: string) => column.current?.querySelector<HTMLElement>(`[data-key="${CSS.escape(key)}"]`)?.focus();
  const onKey = (e: ReactKeyboardEvent<HTMLElement>) => {
    const el = (e.target as HTMLElement).closest<HTMLElement>('[data-key]'), key = el?.dataset.key;
    if (!key || e.target !== el || e.altKey) return;
    const at = keys.indexOf(key), r = rows.find(x => x.key === key);
    const go = (to: string | undefined) => {
      if (to === undefined) return;
      pick(to, e.shiftKey ? e : undefined);
      requestAnimationFrame(() => focusRow(to));
    };
    if (e.ctrlKey || e.metaKey) return;
    switch (e.key) {
      case 'ArrowDown': go(keys[at + 1]); break;
      case 'ArrowUp': go(keys[at - 1]); break;
      case 'Home': go(keys[0]); break;
      case 'End': go(keys.at(-1)); break;
      case 'ArrowRight':
        if (r?.folds && !r.open) fold(r.id, false);
        else if (r?.open) go(keys[at + 1]);
        break;
      case 'ArrowLeft':
        if (r?.open) fold(r.id, true);
        else if (r?.depth) go(rows.slice(0, at).reverse().find(x => x.depth < r.depth)?.key);
        break;
      case 'Enter': case ' ': pick(key, e); break;
      case 'F2': if (r && nameKey(r)) setNaming(nameKey(r)); break;
      default: return;
    }
    e.preventDefault();
    e.stopPropagation();
  };
  const onMenu = (e: ReactMouseEvent, r: Row) => {
    e.preventDefault();
    if (!isOn(r)) pick(r.key);
    const b = (e.currentTarget as HTMLElement).getBoundingClientRect(), keyed = !e.clientX && !e.clientY;
    setMenu({ x: keyed ? b.left + 40 : e.clientX, y: keyed ? b.bottom : e.clientY, id: r.kind === 'ground' ? scene?.layers[0]?.id ?? '' : r.id, bone: r.bone, at: r.n });
  };

  // For the rows: one that is not drawn again calls what is so now, with the rows as they are.
  const acts = useRef<RowActs>(null!);
  acts.current = { grab, click, fold, onMenu, name: setNaming };

  const hover = s.hover?.inst;
  return (
    <section ref={column} className={cx('layers', held && 'moving')} aria-label={tr('layers.title')} onKeyDown={onKey}>
      <div className="layers-head">
        <h2 className="ititle">{tr('layers.title')}</h2>
        <AddMenu />
      </div>
      <div className="layers-list" data-scrolls role="tree" aria-label={tr('layers.title')} aria-multiselectable="true">
        <div ref={list} className="rows" role="presentation">
          {rows.map((r, i) => {
            const layer = r.kind === 'layer' || partOf(r) || (r.kind === 'ground' && r.id) ? findLayer(r.id, scene)?.layer : undefined;
            const instance = r.kind === 'component' ? t.instances.find(x => x.id === r.id) : undefined;
            return (
              <RowView key={r.key} r={r} layer={layer} name={nameOf(r)} on={isOn(r)} first={current === r.key} pointed={hover === r.id && !partOf(r) && r.kind !== 'ground'}
                shown={instance ? instance.visible : !layer || r.bone ? null : !hidden(layer.attributes)}
                attached={scene && layer && !r.bone ? attachedName(layer, scene) : ''} missing={!!instance?.missing} naming={!!naming && naming === nameKey(r)} lifted={held?.key === r.key} into={over?.into === r.id && r.kind === 'layer'}
                line={over && !over.into && over.line === i ? over.depth : over && !over.into && over.line === rows.length && i === rows.length - 1 ? -1 - over.depth : null}
                picture={r.kind === 'ground' ? (scene?.assets.some(x => x.pixels && x.id === layer?.attributes.source) ? null : <img src={wallpaperUrl(t.wallpaper.ref)} alt="" draggable={false} />)
                  : instance ? iconOf(instance) : r.kind === 'cut' ? <ShapePicture layer={layerOf(r.id)!} height={56} /> : null}
                acts={acts} />
            );
          })}
        </div>
        {!!scene?.camera.motions.length && (
          <div role="treeitem" aria-level={1} aria-selected={camera} tabIndex={current === CAMERA ? 0 : -1} data-key={CAMERA} className={cx('lrow', camera && 'on')} onClick={e => click(e, CAMERA)}>
            <span className="fold" /><span className="ic">{cameraIcon}</span><span className="nm ellipsis">{tr('layers.camera')}</span>
          </div>
        )}
        {t.room <= 0 && <p className="inote">{tr('inspector.full')}</p>}
      </div>
      <div className="layers-foot" role="tree" aria-label={tr('layers.theme')}>
        {/* What the theme leaves to whoever uses it: a list of its own, in place of this one (ExposedList.tsx). */}
        {scene && (
          <div role="treeitem" aria-level={1} aria-selected={false} tabIndex={-1} className="lrow" onClick={() => openExposed(true)}
            onKeyDown={e => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); openExposed(true); } }}>
            <span className="fold" /><span className="ic"><People16Regular /></span><span className="nm ellipsis">{tr('exposed.title')}</span>
            <span className="xtag num">{tr('exposed.count', { n: scene.settings.length, most: MAX_SETTINGS })}</span>
          </div>
        )}
        <div role="treeitem" aria-level={1} aria-selected={theme} tabIndex={current === THEME_SETTINGS ? 0 : -1} data-key={THEME_SETTINGS} className={cx('lrow', theme && 'on')} onClick={e => click(e, THEME_SETTINGS)}>
          <span className="fold" /><span className="ic"><Settings16Regular /></span><span className="nm ellipsis">{tr('layers.theme')}</span>
        </div>
      </div>
      {held && <span className="drag-tip" style={{ left: held.x + 14, top: held.y + 10 }} aria-hidden="true">{held.label}</span>}
      <div role="status" className={cx('stop-tip', !stop && 'sr')} style={stop?.at}>{stop && tr('outline.stop', { name: stop.name })}</div>
      <ItemMenu at={menu} onClose={() => setMenu(null)} onRename={setNaming} />
    </section>
  );
}

// What it is selected as a part of its layer.
const partOf = (r: Row) => (r.bone ? bonePart(r.bone) : null);
// What its name is kept under; empty for what is not named here.
function nameKey(r: Row): string {
  const layer = r.bone && sceneLayer(r.id);
  return layer ? (r.n === undefined ? chainName(layer, r.bone!) : boneNameKey(layer, { chain: r.bone!, at: r.n })) : r.kind === 'layer' ? r.id : '';
}
function nameOf(r: Row): string {
  if (r.kind === 'component') return (instOf(r.id) as { label?: string } | undefined)?.label ?? r.id;
  if (r.kind === 'cut') return layerOf(r.id)?.name ?? r.id;
  const layer = sceneLayer(r.id);
  if (r.kind === 'ground' && !layer?.named) return tr('outline.background');
  if (!layer) return r.id;
  if (r.bone) {
    const c = chainsOf(layer).find(x => x.id === r.bone);
    return !c ? r.bone : r.n !== undefined ? boneLabel(c, r.n) : countOf(c) === 1 ? boneLabel(c, 0) : c.name;
  }
  return layerName(layer);
}

interface RowActs {
  grab(e: ReactPointerEvent<HTMLElement>, r: Row): void;
  click(e: ReactMouseEvent, key: string): void;
  fold(id: string, on: boolean): void;
  onMenu(e: ReactMouseEvent, r: Row): void;
  name(id: string): void;
}
interface RowProps {
  r: Row;
  layer: SceneLayer | undefined;
  name: string;
  on: boolean;
  first: boolean;      // where the keyboard comes into the list
  pointed: boolean;
  shown: boolean | null;
  attached: string;    // what it is attached to, in words
  missing: boolean;
  naming: boolean;
  lifted: boolean;
  into: boolean;
  line: number | null;  // a line over it, this far in; below -1, under it
  picture: ReactNode;
  acts: RefObject<RowActs>;
}

// What the pointer is over in the list is marked on the stage, and the other way round.
function hoverOn(r: Row, on: boolean) {
  const { hover } = getState();
  if (r.kind === 'ground') return;
  if (on) setState({ hover: { inst: r.id, pk: r.bone ?? null } });
  else if (hover?.inst === r.id) setState({ hover: null });
}

function show(r: Row, on: boolean) {
  if (r.kind === 'component') editTheme('visible', { instance: r.id, on });
  else showLayers(chosen().includes(r.id) ? chosen() : [r.id], on);
}

// Drawn again only when something of its own changed; what it calls is the list's of the moment.
const RowView = memo(function RowView({ r, layer, name, on, first, pointed, shown, attached, missing, naming, lifted, into, line, picture, acts }: RowProps) {
  const inset = (n: number) => ({ left: 8 + n * STEP });
  // How many effects a layer has: they are in the right column.
  const effects = r.kind !== 'bone' ? layer?.effects.length ?? 0 : 0;
  return (
    <div role="treeitem" aria-level={r.depth + 1} aria-selected={on} aria-expanded={r.folds ? !!r.open : undefined} aria-label={name} tabIndex={first ? 0 : -1} data-row={r.key} data-key={r.key}
      className={cx('lrow', r.kind, on && 'on', pointed && 'hover', shown === false && 'hidden', lifted && 'lifted', into && 'into')} style={{ paddingLeft: r.depth * STEP }}
      onPointerDown={e => acts.current.grab(e, r)} onClick={e => acts.current.click(e, r.key)} onContextMenu={e => acts.current.onMenu(e, r)}
      onDoubleClick={() => nameKey(r) && acts.current.name(nameKey(r))} onPointerEnter={e => !e.buttons && hoverOn(r, true)} onPointerLeave={e => !e.buttons && hoverOn(r, false)}>
      {line !== null && <span className="drop-line" style={line < 0 ? { ...inset(-1 - line), top: 'auto', bottom: -1 } : inset(line)} aria-hidden="true" />}
      <button type="button" className="fold" tabIndex={-1} hidden={!r.folds} aria-label={r.folds ? tr(r.open ? 'layers.fold' : 'layers.unfold', { name }) : undefined}
        onClick={e => { e.stopPropagation(); acts.current.fold(r.id, !!r.open); }} onDoubleClick={e => e.stopPropagation()}>
        {r.open ? <ChevronDown12Regular /> : <ChevronRight12Regular />}
      </button>
      {!r.folds && <span className="fold" />}
      <span className="ic">{picture ?? (r.bone ? boneIcon : layer && <LayerPicture layer={layer} />)}</span>
      {naming && layer ? <NameBox id={nameKey(r)} name={name} done={() => acts.current.name('')} /> : (
        <span className="nm" title={name}>
          <span className="ellipsis">{name}</span>
          {(missing || r.kind === 'cut') && <small className="ellipsis">{tr(missing ? 'inspector.missing' : 'outline.layer')}</small>}
          {attached && <small className="attached" title={tr('layers.attached', { name: attached })}><Link12Regular aria-hidden="true" /><span className="ellipsis">{attached}</span></small>}
        </span>
      )}
      {!naming && effects > 0 && <span className="tag num" title={tn('layers.effects', effects)}>fx {effects}</span>}
      {shown !== null && (
        <IconButton size="sm" quiet className="eye" tabIndex={r.kind === 'component' ? 0 : -1} role="switch" aria-checked={shown} label={tr('inspector.show_named', { name })} tip={tr(shown ? 'layers.hide' : 'layers.show', { name })}
          icon={shown ? <Eye16Regular /> : <EyeOff16Regular />} onClick={e => { e.stopPropagation(); show(r, !shown); }} onDoubleClick={e => e.stopPropagation()} />
      )}
    </div>
  );
}, (a, b) => (Object.keys(a) as (keyof RowProps)[]).every(k => (k === 'r' ? same(a.r, b.r) : k === 'picture' ? !a.picture === !b.picture && a.r.kind !== 'ground' && a.r.kind !== 'cut' : a[k] === b[k])));
const same = (a: Row, b: Row) => a.key === b.key && a.depth === b.depth && a.folds === b.folds && a.open === b.open && a.parent === b.parent && a.at === b.at && a.kind === b.kind && a.n === b.n;

// The name of a layer or a chain of bones, typed in its row. An empty one gives it back the name of what it is.
function NameBox({ id, name, done }: { id: string; name: string; done: () => void }) {
  const [text, setText] = useState(name);
  const over = useRef(false);
  const row = useRef<HTMLElement | null>(null);
  const end = (keep: boolean) => {
    if (over.current) return;
    over.current = true;
    if (keep && text.trim() !== name) edit([{ do: 'rename', id, name: text.trim() }]);
    done();
    row.current?.focus();
  };
  return (
    <input className="name-box" ref={el => { if (el && !row.current) { row.current = el.closest('[data-key]'); el.focus(); el.select(); } }} value={text} maxLength={64} spellCheck={false} aria-label={tr('layers.name')}
      onChange={e => setText(e.currentTarget.value)} onBlur={() => end(true)} onClick={e => e.stopPropagation()} onDoubleClick={e => e.stopPropagation()}
      onKeyDown={e => {
        e.stopPropagation();
        if (e.nativeEvent.isComposing) return;
        if (e.key === 'Enter') end(true);
        if (e.key === 'Escape') end(false);
      }} />
  );
}
