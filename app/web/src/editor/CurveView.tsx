// The timeline's curve view, in the dope sheet's place (Timeline.tsx switches between them): the tracks' names in the
// same column, each track's in the colour its curve is drawn in, and beside them the curves of the tracks shown
// (CurveCanvas.tsx) on the ruler's time, under a line of numbers for the key selected. A track's name picks it, so
// that only the curves picked show (Shift adds, Ctrl adds or takes away; picked again, every curve shows); a layer's,
// an effect's or a bone's picks every track under it. Keys selected are the dope sheet's (keying.ts), and K, Ctrl+C
// and Ctrl+V do here what they do there. Tracks that follow an input rather than time are listed and not drawn, unless
// the clip they are in is open (clipview.ts): then the curves go along that clip's own time, or its input.
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover } from '@fluentui/react-components';
import { ChevronDown12Regular, ChevronRight12Regular } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type MouseEvent as ReactMouseEvent, type ReactNode } from 'react';
import { t as tr } from '../i18n';
import { getState, select } from '../store';
import type { CatalogAttribute, ProjectScene } from '../types';
import { cx } from '../ui/controls';
import { cutAt, scaled, shapeText, type Applied, type CurveOp, type Picked } from './curves';
import { CURVE_COLOURS, CurveCanvas, KeyFields, type Curve, type CurveHost } from './CurveCanvas';
import { ROW, useClosed } from './DopeSheet';
import { ClipItems, ClipTag, rowTracks } from './ClipBar';
import { inputText, isShare, readInput, snapHead } from './clipview';
import { copySelected, hasCopied, keepSheet, keyTracks, keying, pasteHere, selectSheet, setShownTracks, useKeying } from './keying';
import { pickBone } from './posing';
import { addedAs, CAMERA, effectInfo, effectPart, findLayer, isGround, selectedLayer, SHAPE, theCatalog, type Edit } from './scene';
import { scaleOf } from './scenewords';
import { isInput, keysOfMotion, lieOf, localAt, movedTo, passesIn, shiftRoom, trackKey, written, type Open, type Run, type Selection, type SheetRow, type View } from './sheet';
import { FRAMES } from './stageclock';
import { keyRemove, keysEase, keySet, keysMove, tracksOf, type KeysOf, type Track, type TrackRef } from './tracks';

// The line of numbers over the curves.
const FIELDS = 34;

export function CurveView({ top, rows, view, s, open, onView, most, pad, children }: {
  top: number; rows: SheetRow[]; view: View; s: ProjectScene; open: Open | null; onView: (v: View) => void; most: number; pad: number; children?: ReactNode;
}) {
  const k = useKeying();
  const area = useRef<HTMLDivElement>(null), scroller = useRef<HTMLElement | null>(null);
  const [height, setHeight] = useState(0);
  const dragging = useRef(false);
  useLayoutEffect(() => {
    const a = area.current, el = (scroller.current = a?.parentElement ?? null);
    if (!el || !a) return;
    const measure = () => setHeight(Math.max(0, el.clientHeight - top));
    const ro = new ResizeObserver(measure);
    ro.observe(el);
    measure();
    return () => ro.disconnect();
  }, [top]);

  // The tracks listed, in order, each with its colour; those whose curves show.
  const tracks = useMemo(() => new Map(tracksOf(s).map(t => [trackKey(t.ref), t])), [s]);
  const listed = rows.filter(r => r.kind === 'track').map(r => r.of[0]);
  // K keys these where nothing is picked or selected, as it does the dope sheet's.
  setShownTracks(listed);
  const colourOf = new Map(listed.map((ref, n) => [trackKey(ref), CURVE_COLOURS[n % CURVE_COLOURS.length]]));
  const pickedHere = k.picked.filter(key => colourOf.has(key));
  const shown = pickedHere.length ? listed.filter(ref => pickedHere.includes(trackKey(ref))) : listed;
  const curves = useMemo(() => {
    const out: Curve[] = [];
    for (const ref of shown) {
      const t = tracks.get(trackKey(ref));
      const c = t && curveOf(t, s, open, colourOf.get(trackKey(ref))!);
      if (c) out.push(c);
    }
    return out;
  }, [s, open, shown.map(trackKey).join('\n'), colourOf.size]);
  const refs = useMemo(() => new Map(listed.map(r => [trackKey(r), r])), [listed.map(trackKey).join('\n')]);

  // Keys selected, of the curves shown.
  const picked: Picked = new Map();
  for (const [key, v] of k.selected) if (curves.some(c => c.id === key)) picked.set(key, v.at);
  const pick = (p: Picked) => {
    const sel: Selection = new Map();
    for (const [key, at] of p) {
      const ref = refs.get(key);
      if (ref) sel.set(key, { ref, at });
    }
    selectSheet(sel, keying().picked);
  };
  // Keys selected that are gone are let go of, except while a drag lasts, which follows what it moves.
  useEffect(() => { if (!dragging.current) keepSheet(s); }, [s]);

  const host: CurveHost = {
    edits: (op, before, a) => editsOf(op, refs, before as Curve[], a.shapes),
    room: (p, list) => shiftRoom([...p].map(([id, at]) => ({ at, length: list.find(c => c.id === id)?.length ?? 0, low: open?.low }))),
    snap: snapHead,
    step: open?.step ?? 1 / FRAMES,
    low: open?.low,
    text: open?.input ? at => inputText(open.input, at) : undefined,
    settled: (op, ok) => {
      if (!ok) return;
      if (op.kind === 'move') {
        // Where the keys moved to, which the scene, if it is not here yet, is about to have.
        const lengths = new Map(curves.map(c => [c.id, c.length])), sel: Selection = new Map();
        for (const [id, at] of op.picked) {
          const ref = refs.get(id);
          if (ref) sel.set(id, { ref, at: at.map(a => +movedTo(a, op.by, 1, 0, lengths.get(id) ?? Infinity, open?.low).toFixed(4)) });
        }
        selectSheet(sel, keying().picked);
      } else if (op.kind === 'add') {
        const ref = refs.get(op.id);
        if (ref) selectSheet(new Map([[op.id, { ref, at: [op.at] }]]), keying().picked);
      }
    },
    key: e => {
      const mod = e.ctrlKey || e.metaKey, low = e.key.toLowerCase();
      if (mod && low === 'c') copySelected();
      else if (mod && low === 'v') pasteHere(selectedLayer()?.id ?? null);
      else if (!mod && !e.altKey && low === 'k') keyTracks();
      else return false;
      return true;
    },
    menu: (
      <>
        <MenuItem secondaryContent="Ctrl+C" disabled={!k.selected.size} onClick={() => copySelected()}>{tr('keys.copy')}</MenuItem>
        <MenuItem secondaryContent="Ctrl+V" disabled={!hasCopied()} onClick={() => pasteHere(selectedLayer()?.id ?? null)}>{tr('keys.paste')}</MenuItem>
        <ClipItems />
        <MenuDivider />
      </>
    ),
  };

  // The menu of the names, which does with clips what the dope sheet's does.
  const [menu, setMenu] = useState<{ x: number; y: number } | null>(null);
  const target = useMemo(() => (menu ? { getBoundingClientRect: () => new DOMRect(menu.x, menu.y, 0, 0) } : null), [menu]);

  /* --- the names --- */
  const [, setClosed] = useClosed();
  const name = (row: SheetRow, e: ReactMouseEvent) => {
    const how = e.shiftKey ? 'add' : e.ctrlKey || e.metaKey ? 'toggle' : 'only';
    const mine = row.of.map(trackKey).filter(key => colourOf.has(key)), was = keying().picked;
    let next: string[];
    if (how === 'only') next = mine.length && mine.every(key => was.includes(key)) && was.every(key => mine.includes(key)) ? [] : mine;
    else if (how === 'add') next = [...new Set([...was, ...mine])];
    else next = mine.every(key => was.includes(key)) ? was.filter(key => !mine.includes(key)) : [...new Set([...was, ...mine])];
    selectSheet(keying().selected, next);
    // A layer's, an effect's or a bone's name selects it on the stage and in the panel too.
    // The background is selected as its row in the list selects it: as nothing else.
    if (row.kind === 'holder') select(row.holder === CAMERA ? CAMERA : isGround(row.holder) ? null : row.holder, null, getState().also.includes(row.holder) ? getState().also : []);
    // A bone's, or its chain's, is picked to be posed.
    else if (row.bone) pickBone(row.holder, row.bone, true);
    else if (row.kind === 'part' && !row.key.includes('/') && findLayer(row.holder)) select(row.holder, effectPart(row.key.slice(row.key.indexOf('|') + 1)));
  };

  return (
    <>
      <div className="time-names" role="tree" aria-label={tr('timeline.tracks')}>
        {rows.map(row => {
          const key = row.kind === 'track' ? trackKey(row.of[0]) : '', picked = !!key && pickedHere.includes(key);
          const colour = key ? colourOf.get(key) : undefined, drawn = !!key && curves.some(c => c.id === key);
          return (
            <div key={row.key} role="treeitem" aria-level={row.depth + 1} aria-expanded={row.kind === 'track' ? undefined : row.open} aria-selected={picked || undefined}
              className={cx('time-name', row.kind, picked && 'picked', key && !drawn && 'undrawn')} style={{ paddingLeft: 6 + row.depth * 14, ...(colour ? { borderLeftColor: colour } : {}) }}
              title={row.label} onClick={e => name(row, e)} onContextMenu={e => { e.preventDefault(); rowTracks(row); setMenu({ x: e.clientX, y: e.clientY }); }}>
              {row.kind === 'track' ? <span className="twist" /> : (
                <button type="button" className="twist" tabIndex={-1} aria-label={tr(row.open ? 'timeline.fold' : 'timeline.unfold', { name: row.label })}
                  onClick={e => { e.stopPropagation(); setClosed(row.key, !!row.open); }}>
                  {row.open ? <ChevronDown12Regular /> : <ChevronRight12Regular />}
                </button>
              )}
              <span className="ellipsis">{row.label}</span>
              {row.added && <span className="tag">{tr('timeline.added')}</span>}
              {row.clip && !open && <ClipTag clip={row.clip} s={s} />}
            </div>
          );
        })}
      </div>
      <div ref={area} className="time-keys time-curves" data-own-keys style={{ height: Math.max(rows.length * ROW, height) }}>
        <KeyFields curves={curves} picked={picked} host={host} time={!open?.input ? 'seconds' : isShare(open.input) ? 'part' : { text: at => inputText(open.input, at), read: text => readInput(open.input, text) }} className="time-fields" />
        <CurveCanvas curves={curves} picked={picked} onPick={pick} view={view} onView={v => onView({ ...view, ...v })} most={most} pad={pad} host={host} length={s.length || 12}
          label={tr('timeline.curves')} style={{ top: top + FIELDS, height: Math.max(0, height - FIELDS) }} onDrag={on => { dragging.current = on; }} />
        {children}
      </div>
      <Menu open={!!menu} onOpenChange={(_, d) => { if (!d.open) setMenu(null); }} positioning={{ target, position: 'below', align: 'start', offset: 2 }}>
        <MenuPopover className="menu"><MenuList><ClipItems first /></MenuList></MenuPopover>
      </Menu>
    </>
  );
}

// A track as a curve: its keys on the scene's time, each time its run comes round, or on the time of the clip that is
// open; none for one along an input otherwise. Its
// values are shown as the properties panel shows them (scenewords.ts scaleOf): in the picture's pixels, per cent,
// degrees; what is written is what is shown divided by `factor`.
function curveOf(t: Track, s: ProjectScene, open: Open | null, colour: string): Curve | null {
  const along = lieOf(t, s, open);
  if (isInput(along)) return null;
  const run: Run = along, like = t.motion.keys?.[0]?.value ?? '0';
  const colours = /^#/.test(like.trim()) || (like.startsWith('$') && s.settings?.find(x => x.id === like.slice(1))?.kind === 'color');
  const shown = colours ? { factor: 1, digits: 3, unit: '' } : shownOf(t.ref, s);
  return {
    id: trackKey(t.ref), colour, colours, like, length: run.length, low: run.low, ...shown,
    keys: keysOfMotion(t.motion, s).map(k => (shown.factor === 1 ? k : { ...k, v: k.v.map(x => x * shown.factor), ...(k.handles ? { handles: scaled(k.handles, shown.factor) } : {}) })),
    passes: (from, to) => passesIn(run, from, to),
    hold: time => localAt(run, time),
    faint: !!run.main,
    first: passesIn(run, 0, Infinity, 1)[0],
    own: run.main || run.open ? 0 : run.length,
  };
}
// How the properties panel shows a property of a layer, an effect, a bone or the camera.
function shownOf(ref: TrackRef, s: ProjectScene): { factor: number; digits: number; unit: string } {
  const plain = { factor: 1, digits: 2, unit: '' };
  if (!ref.id || ref.id === CAMERA) {
    if (ref.property === 'rotation') return { factor: 1, digits: 1, unit: '°' };
    return { factor: 100, digits: 1, unit: '%' };
  }
  const slash = ref.id.indexOf('/'), layer = findLayer(slash > 0 ? ref.id.slice(0, slash) : ref.id, s)?.layer;
  if (!layer) return plain;
  const dot = ref.property.indexOf('.'), owner = dot > 0 ? ref.property.slice(0, dot) : '', name = ref.property.slice(dot + 1);
  // An additive track's weight, from nothing to all of it.
  if (name === 'weight' && owner && !layer.effects.some(e => e.id === owner)) return { factor: 100, digits: 0, unit: '%' };
  const catalog = theCatalog();
  let of = 'node', a: CatalogAttribute | undefined, as = layer.attributes.preset ?? '';
  if (slash > 0 && ref.id.startsWith(SHAPE, slash + 1)) {
    // A shape of the layer's rig: its weight.
    of = 'shape';
    a = catalog?.layers.shape?.find(x => x.name === ref.property);
  } else if (slash > 0) {
    of = owner === 'sway' ? 'sway' : 'bone';
    a = catalog?.layers[of as 'sway' | 'bone']?.find(x => x.name === (owner === 'sway' ? name : ref.property));
  } else if (owner) {
    const effect = layer.effects.find(e => e.id === owner);
    if (effect) {
      of = effect.type;
      as = addedAs(effect);
      a = effectInfo(effect.type)?.params.find(x => x.name === name);
    }
  } else {
    a = catalog?.layers.node.find(x => x.name === ref.property);
    if (!a && layer.kind !== 'group') {
      of = layer.kind;
      a = catalog?.layers[layer.kind]?.find(x => x.name === ref.property);
    }
  }
  if (!a) return plain;
  const c = scaleOf(of, a, as, layer.attributes.full === 'true' && !findLayer(layer.id, s)?.groups.length, !owner && slash < 0 && layer.attributes.space === 'screen');
  return { factor: c.factor, digits: c.digits, unit: c.unit };
}

// The edits of a change of the curves (curves.ts CurveOp), as the native side takes them: keys moved together, their
// handles kept as they lay with the control points it changed; eases and handles; a value; a key added; keys deleted.
function editsOf(op: CurveOp, refs: Map<string, TrackRef>, before: Curve[], shapes: Applied['shapes']): Edit[] {
  const keysOf = (p: Picked): KeysOf[] => [...p].flatMap(([id, at]) => (refs.has(id) ? [{ ...refs.get(id)!, at }] : []));
  const curve = (id: string) => before.find(c => c.id === id);
  // Values as written: what is shown divided by what it is shown times.
  const like = (id: string) => curve(id)?.like ?? '0', factor = (id: string) => curve(id)?.factor || 1;
  const value = (id: string, v: number[]) => written(v.map(x => x / factor(id)), like(id));
  switch (op.kind) {
    case 'move': {
      // Keys of several curves moved up and down together move each by as much as is shown.
      const factors = new Set([...op.picked.keys()].map(factor));
      const moves = factors.size <= 1 || op.dv === 0 ? [keysMove(keysOf(op.picked), { by: op.by, value: op.dv / ([...factors][0] ?? 1) })]
        : [...op.picked].map(([id, at]) => keysMove(keysOf(new Map([[id, at]])), { by: op.by, value: op.dv / factor(id) }));
      return [
        ...moves,
        ...shapes.filter(b => refs.has(b.id)).map(b => keySet(refs.get(b.id)!, { at: +b.at.toFixed(4), ease: 'bezier', ...shapeText(b, 1 / factor(b.id)) })),
      ];
    }
    case 'ease': {
      const same = op.changes.every(c => c.ease === op.changes[0]?.ease && c.ease !== 'bezier');
      if (same && op.changes.length) {
        const by = new Map<string, number[]>();
        for (const c of op.changes) by.set(c.id, [...(by.get(c.id) ?? []), c.at]);
        return [keysEase(keysOf(by), op.changes[0].ease)];
      }
      return op.changes.filter(c => refs.has(c.id)).map(c => keySet(refs.get(c.id)!, { at: c.at, ease: c.ease, ...shapeText(c, 1 / factor(c.id)) }));
    }
    case 'value':
      return refs.has(op.id) ? [keySet(refs.get(op.id)!, { at: op.at, value: value(op.id, op.v) })] : [];
    case 'add': {
      // In a stretch with handles the native side cuts them in two, as `applied` does, for a key that says no ease.
      const cuts = cutAt(curve(op.id)?.keys ?? [], op.at) >= 0;
      return refs.has(op.id) ? [keySet(refs.get(op.id)!, { at: op.at, value: value(op.id, op.v), ...(cuts ? {} : { ease: op.ease }) })] : [];
    }
    case 'remove':
      return keysOf(op.picked).map(k => keyRemove(k, k.at));
  }
}
