// The timeline's column of names, beside the dope sheet's keys or the curves: a row for each layer, effect, bone and
// track that shows, which folds what is under it (with Alt, every row beside it too). Only the rows that show are there,
// so that hundreds of tracks cost no more than a screenful.
import { ChevronDown12Regular, ChevronRight12Regular, Edit12Regular } from '@fluentui/react-icons';
import { useEffect, useLayoutEffect, useRef, useState, type MouseEvent as ReactMouseEvent } from 'react';
import { t as tr } from '../i18n';
import { getState, select } from '../store';
import type { ProjectScene } from '../types';
import { cx } from '../ui/controls';
import { MuteSolo, TrackNameInput } from './AddedTracks';
import { ClipTag, rowTracks } from './ClipBar';
import { trackName } from './keyframes';
import { isTarget, useKeying } from './keying';
import { pickBone } from './posing';
import { CAMERA, effectPart, findLayer, isGround } from './scene';
import { beginsFolded, trackKey, type Folded, type Open, type SheetRow } from './sheet';

export const ROW = 24;
// So many rows more than show are drawn on either side, and they are changed that many at a time.
const MORE = 8;

// What a row's name hides under it while it is folded, kept while the window lasts: the rows that are not as they begin
// (sheet.ts beginsFolded), and what that comes to, which is another each time one is folded or opened.
const turned = new Set<string>();
const foldedNow = (): Folded => ({ has: key => turned.has(key) !== beginsFolded(key) });
let folded = foldedNow();
const foldListeners = new Set<() => void>();
export function foldRows(keys: Iterable<string>, close: boolean) {
  for (const key of keys) {
    if (close !== beginsFolded(key)) turned.add(key);
    else turned.delete(key);
  }
  folded = foldedNow();
  foldListeners.forEach(f => f());
}
export function useFoldedRows(): Folded {
  const [, redraw] = useState(0);
  useEffect(() => {
    const f = () => redraw(n => n + 1);
    foldListeners.add(f);
    return () => { foldListeners.delete(f); };
  }, []);
  return folded;
}
// Folds or unfolds a row; with `beside`, every one as deep under the same row as well.
function fold(rows: SheetRow[], at: number, beside: boolean) {
  const row = rows[at], keys = [row.key];
  if (beside) {
    const step = (by: 1 | -1) => {
      for (let i = at + by; i >= 0 && i < rows.length && rows[i].depth >= row.depth; i += by) if (rows[i].depth === row.depth && rows[i].kind !== 'track') keys.push(rows[i].key);
    };
    step(-1);
    step(1);
  }
  foldRows(keys, !!row.open);
}

// What a row is of, selected on the stage and in the panel: a layer, an effect, a bone. A track's row selects none.
export function followRow(row: SheetRow) {
  // The background is selected as its row in the list selects it: as nothing else.
  if (row.kind === 'holder') select(row.holder === CAMERA ? CAMERA : isGround(row.holder) ? null : row.holder, null, getState().also.includes(row.holder) ? getState().also : []);
  // A chain's physics: the chain, whose panel has it.
  else if (row.made && row.bone) pickBone(row.holder, row.bone);
  // A bone's, or its chain's, is picked to be posed.
  else if (row.bone) pickBone(row.holder, row.bone, true);
  else if (row.kind === 'part' && !row.key.includes('/') && findLayer(row.holder)) select(row.holder, effectPart(row.key.slice(row.key.indexOf('|') + 1)));
}

// `colours` and `drawn`, in the curve view: what each track's curve is drawn in, and which are.
// An additive track's has its two switches after it, and of a value with such tracks the one that takes what is done on the
// stage is marked with a pen. Pressed twice, an additive track's name is typed over.
export function TrackNames({ rows, s, open, top, picked, colours, drawn, naming = '', onNaming, onName, onMenu }: {
  rows: SheetRow[]; s: ProjectScene; open: Open | null; top: number; picked: ReadonlySet<string>;
  colours?: ReadonlyMap<string, string>; drawn?: ReadonlySet<string>;
  naming?: string; onNaming: (key: string) => void;  // the row whose name is typed over, by its key
  onName: (row: SheetRow, e: ReactMouseEvent) => void; onMenu: (at: { x: number; y: number }, row: SheetRow) => void;
}) {
  useKeying();
  const column = useRef<HTMLDivElement>(null);
  const [from, setFrom] = useState(0);
  const [height, setHeight] = useState(0);
  useLayoutEffect(() => {
    const el = column.current?.parentElement;
    if (!el) return;
    const see = () => {
      setFrom(Math.floor(el.scrollTop / ROW / MORE) * MORE);
      setHeight(el.clientHeight - top);
    };
    const ro = new ResizeObserver(see);
    ro.observe(el);
    see();
    el.addEventListener('scroll', see);
    return () => { ro.disconnect(); el.removeEventListener('scroll', see); };
  }, [top]);
  const first = Math.max(0, Math.min(from, rows.length) - MORE), last = Math.min(rows.length, from + Math.ceil(height / ROW) + 2 * MORE);
  return (
    <div ref={column} className="time-names" role="tree" aria-label={tr('timeline.tracks')} style={{ height: rows.length * ROW }}>
      {first > 0 && <div style={{ height: first * ROW }} aria-hidden="true" />}
      {rows.slice(first, last).map((row, n) => {
        const key = row.ref ? trackKey(row.ref) : '', chosen = !!key && picked.has(key), colour = key && row.of.length ? colours?.get(key) : undefined;
        return (
          <div key={row.key} role="treeitem" aria-level={row.depth + 1} aria-expanded={row.kind === 'track' ? undefined : row.open} aria-selected={chosen || undefined}
            className={cx('time-name', row.kind, row.muted && 'muted', chosen && 'picked', drawn && key && !drawn.has(key) && 'undrawn')} style={{ paddingLeft: 6 + row.depth * 14, ...(colour ? { borderLeftColor: colour } : {}) }}
            title={row.added ? `${row.made ? tr('bones.physics') : tr('timeline.added')} · ${row.label}` : row.label} onClick={e => onName(row, e)} onContextMenu={e => { e.preventDefault(); rowTracks(row); onMenu({ x: e.clientX, y: e.clientY }, row); }}
            onDoubleClick={row.added && !row.made ? () => onNaming(row.key) : undefined}>
            {row.kind === 'track' ? <span className="twist">{row.ref && isTarget(row.ref, s) && <Edit12Regular className="target" aria-label={tr('track.target')} title={tr('track.target')} />}</span> : (
              <button type="button" className="twist" tabIndex={-1} aria-label={tr(row.open ? 'timeline.fold' : 'timeline.unfold', { name: row.label })} title={tr(row.open ? 'timeline.fold.tip' : 'timeline.unfold.tip')}
                onClick={e => { e.stopPropagation(); fold(rows, first + n, e.altKey); }}>
                {row.open ? <ChevronDown12Regular /> : <ChevronRight12Regular />}
              </button>
            )}
            {row.added && naming === row.key ? <TrackNameInput track={row.ref!} s={s} onDone={() => onNaming('')} /> : <span className="ellipsis">{row.label}</span>}
            {row.clip && !open && <ClipTag clip={row.clip} s={s} small={row.added} />}
            {row.added ? <MuteSolo tracks={[row.ref!]} name={row.made ? row.label : trackName(row.ref!.id, row.ref!.track!, s)} s={s} />
              : row.made && row.kind === 'part' && <MuteSolo tracks={row.of.filter(r => r.track)} name={row.label} s={s} />}
          </div>
        );
      })}
    </div>
  );
}
