// The timeline's curve view, in the dope sheet's place (Timeline.tsx switches between them): the tracks' names in the
// same column, each track's in the colour its curve is drawn in, and beside them the curves of the tracks shown
// (CurveCanvas.tsx) on the ruler's time, under a line of numbers for the key selected. A track's name picks it, so
// that only the curves picked show (Shift adds, Ctrl adds or takes away; picked again, every curve shows); a layer's,
// an effect's or a bone's picks every track under it. Keys selected are the dope sheet's (keying.ts), and K, Ctrl+C
// and Ctrl+V do here what they do there. Tracks that follow an input rather than time are listed and not drawn.
import { MenuItem } from '@fluentui/react-components';
import { ChevronDown12Regular, ChevronRight12Regular } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type MouseEvent as ReactMouseEvent, type ReactNode } from 'react';
import { t as tr } from '../i18n';
import { getState, select } from '../store';
import type { ProjectScene } from '../types';
import { cx } from '../ui/controls';
import { bezierText, type CurveOp, type Picked } from './curves';
import { CURVE_COLOURS, CurveCanvas, KeyFields, type Curve, type CurveHost } from './CurveCanvas';
import { ROW, useClosed } from './DopeSheet';
import { copySelected, hasCopied, keepSheet, keyTracks, keying, pasteHere, selectSheet, useKeying } from './keying';
import { CAMERA, effectPart, findLayer, scene, type Edit } from './scene';
import { alongOf, isInput, keysOfMotion, localAt, movedTo, passesIn, shiftRoom, trackKey, written, type Run, type Selection, type SheetRow, type View } from './sheet';
import { FRAMES, onFrame } from './stageclock';
import { keyRemove, keysEase, keySet, keysMove, tracksOf, type KeysOf, type Track, type TrackRef } from './tracks';

// The line of numbers over the curves.
const FIELDS = 34;

export function CurveView({ top, rows, view, s, onView, most, pad, children }: {
  top: number; rows: SheetRow[]; view: View; s: ProjectScene; onView: (v: View) => void; most: number; pad: number; children?: ReactNode;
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
  const colourOf = new Map(listed.map((ref, n) => [trackKey(ref), CURVE_COLOURS[n % CURVE_COLOURS.length]]));
  const pickedHere = k.picked.filter(key => colourOf.has(key));
  const shown = pickedHere.length ? listed.filter(ref => pickedHere.includes(trackKey(ref))) : listed;
  const curves = useMemo(() => {
    const out: Curve[] = [];
    for (const ref of shown) {
      const t = tracks.get(trackKey(ref));
      const c = t && curveOf(t, s, colourOf.get(trackKey(ref))!);
      if (c) out.push(c);
    }
    return out;
  }, [s, shown.map(trackKey).join('\n'), colourOf.size]);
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
    edits: (op, before, a) => editsOf(op, refs, before as Curve[], a.beziers),
    room: (p, list) => shiftRoom([...p].map(([id, at]) => ({ at, length: list.find(c => c.id === id)?.length ?? 0 }))),
    snap: onFrame,
    step: 1 / FRAMES,
    settled: (op, ok) => {
      const now = scene();
      if (!ok || !now) return;
      if (op.kind === 'move') {
        const lengths = new Map(curves.map(c => [c.id, c.length]));
        keepSheet(now, (ref, at) => movedTo(at, op.by, 1, 0, lengths.get(trackKey(ref)) ?? Infinity), 0.002);
      } else if (op.kind === 'add') {
        const ref = refs.get(op.id);
        if (ref) selectSheet(new Map([[op.id, { ref, at: [op.at] }]]), keying().picked);
      }
    },
    key: e => {
      const mod = e.ctrlKey || e.metaKey, low = e.key.toLowerCase();
      if (mod && low === 'c') copySelected();
      else if (mod && low === 'v') pasteHere(getState().sel.inst);
      else if (!mod && !e.altKey && low === 'k') keyTracks();
      else return false;
      return true;
    },
    menu: (
      <>
        <MenuItem secondaryContent="Ctrl+C" disabled={!k.selected.size} onClick={() => copySelected()}>{tr('keys.copy')}</MenuItem>
        <MenuItem secondaryContent="Ctrl+V" disabled={!hasCopied()} onClick={() => pasteHere(getState().sel.inst)}>{tr('keys.paste')}</MenuItem>
      </>
    ),
  };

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
    // A layer's or an effect's name selects it on the stage and in the panel too.
    if (row.kind === 'holder') select(row.holder === CAMERA ? CAMERA : row.holder, null, getState().also.includes(row.holder) ? getState().also : []);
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
              title={row.label} onClick={e => name(row, e)}>
              {row.kind === 'track' ? <span className="twist" /> : (
                <button type="button" className="twist" tabIndex={-1} aria-label={tr(row.open ? 'timeline.fold' : 'timeline.unfold', { name: row.label })}
                  onClick={e => { e.stopPropagation(); setClosed(row.key, !!row.open); }}>
                  {row.open ? <ChevronDown12Regular /> : <ChevronRight12Regular />}
                </button>
              )}
              <span className="ellipsis">{row.label}</span>
              {row.added && <span className="tag">{tr('timeline.added')}</span>}
            </div>
          );
        })}
      </div>
      <div ref={area} className="time-keys time-curves" data-own-keys style={{ height: Math.max(rows.length * ROW, height) }}>
        <KeyFields curves={curves} picked={picked} host={host} time="seconds" className="time-fields" />
        <CurveCanvas curves={curves} picked={picked} onPick={pick} view={view} onView={v => onView({ ...view, ...v })} most={most} pad={pad} host={host}
          label={tr('timeline.curves')} style={{ top: top + FIELDS, height: Math.max(0, height - FIELDS) }} onDrag={on => { dragging.current = on; }} />
        {children}
      </div>
    </>
  );
}

// A track as a curve: its keys on the scene's time, each time its run comes round; none for one along an input.
function curveOf(t: Track, s: ProjectScene, colour: string): Curve | null {
  const along = alongOf(t, s);
  if (isInput(along)) return null;
  const run: Run = along, like = t.motion.keys?.[0]?.value ?? '0';
  const colours = /^#/.test(like.trim()) || (like.startsWith('$') && s.settings?.find(x => x.id === like.slice(1))?.kind === 'color');
  return {
    id: trackKey(t.ref), colour, colours, like, keys: keysOfMotion(t.motion, s), length: run.length,
    passes: (from, to) => passesIn(run, from, to),
    hold: time => localAt(run, time),
    faint: !!run.main,
  };
}

// The edits of a change of the curves (curves.ts CurveOp), as the native side takes them: keys moved together, their
// handles kept as they lay with the control points it changed; eases and handles; a value; a key added; keys deleted.
function editsOf(op: CurveOp, refs: Map<string, TrackRef>, before: Curve[], beziers: { id: string; at: number; bezier: [number, number, number, number] }[]): Edit[] {
  const keysOf = (p: Picked): KeysOf[] => [...p].flatMap(([id, at]) => (refs.has(id) ? [{ ...refs.get(id)!, at }] : []));
  const like = (id: string) => before.find(c => c.id === id)?.like ?? '0';
  switch (op.kind) {
    case 'move':
      return [
        keysMove(keysOf(op.picked), { by: op.by, value: op.dv }),
        ...beziers.filter(b => refs.has(b.id)).map(b => keySet(refs.get(b.id)!, { at: +b.at.toFixed(4), ease: 'bezier', bezier: bezierText(b.bezier) })),
      ];
    case 'ease': {
      const same = op.changes.every(c => c.ease === op.changes[0]?.ease && c.ease !== 'bezier');
      if (same && op.changes.length) {
        const by = new Map<string, number[]>();
        for (const c of op.changes) by.set(c.id, [...(by.get(c.id) ?? []), c.at]);
        return [keysEase(keysOf(by), op.changes[0].ease)];
      }
      return op.changes.filter(c => refs.has(c.id)).map(c => keySet(refs.get(c.id)!, { at: c.at, ease: c.ease, ...(c.bezier ? { bezier: bezierText(c.bezier) } : {}) }));
    }
    case 'value':
      return refs.has(op.id) ? [keySet(refs.get(op.id)!, { at: op.at, value: written(op.v, like(op.id)) })] : [];
    case 'add':
      return refs.has(op.id) ? [keySet(refs.get(op.id)!, { at: op.at, value: written(op.v, like(op.id)), ease: op.ease })] : [];
    case 'remove':
      return keysOf(op.picked).map(k => keyRemove(k, k.at));
  }
}
