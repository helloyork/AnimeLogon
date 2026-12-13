// The timeline's curve view, in the dope sheet's place (Timeline.tsx switches between them): the tracks' names in the
// same column, each track's in the colour its curve is drawn in, and beside them the curves of the tracks shown
// (CurveCanvas.tsx) on the ruler's time, under a line of numbers for the key selected. A track's name picks it, so
// that only the curves picked show (Shift adds, Ctrl adds or takes away; picked again, every curve shows); a layer's,
// an effect's or a bone's picks every track under it. Keys selected are the dope sheet's (keying.ts), and K, Ctrl+C
// and Ctrl+V do here what they do there. Tracks that follow an input rather than time are listed and not drawn, unless
// the clip they are in is open (clipview.ts): then the curves go along that clip's own time, or its input.
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover } from '@fluentui/react-components';
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type MouseEvent as ReactMouseEvent, type ReactNode } from 'react';
import { t as tr } from '../i18n';
import type { ProjectScene } from '../types';
import { cutAt, scaled, shapeText, stillOf, type Applied, type CurveOp, type Picked } from './curves';
import { CURVE_COLOURS, CurveCanvas, KeyFields, movedPicks, type Curve, type CurveHost, type Reveal, type Total } from './CurveCanvas';
import { TrackItems } from './AddedTracks';
import { ClipItems } from './ClipBar';
import { inputText, isShare, readInput } from './clipview';
import { alignSelected, keysMoving, onKeysMoving } from './keydrag';
import { holderName, propertyName } from './keyframes';
import { copySelected, hasCopied, heardNow, keepSheet, keyTracks, keying, pasteHere, selectSheet, setShownTracks, useKeying } from './keying';
import { loopOf, plainKeys, smoothLoops, useSmoothLoops } from './loops';
import { scene, selectedLayer, type Edit } from './scene';
import { addedTo, isInput, lieOf, motionsOf, resultAt, silent, tOf, localAt, passesIn, shiftRoom, timeOf, trackKey, tracksByKey, written, type Open, type Run, type Selection, type SheetRow, type View } from './sheet';
import { snapAt, snapFrame } from './snapping';
import { frameRate } from './stageclock';
import { viewKeys } from './timelinekeys';
import { TrackBinding, type Opened } from './TrackBinding';
import { followRow, ROW, TrackNames } from './TrackNames';
import { shownOf, writtenValue } from './trackvalue';
import { KEY_APART, keyRemove, keysEase, keySet, keysMove, type KeysOf, type Track, type TrackRef } from './tracks';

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
  const tracks = tracksByKey(s), smooth = useSmoothLoops();
  const listed = rows.flatMap(r => (r.kind === 'track' ? r.of : []));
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
  }, [s, open, smooth, k.solo, shown.map(trackKey).join('\n'), colourOf.size]);
  // Of each value shown that something is laid over, what it comes to, at the moments of every other pixel: on the main
  // timeline alone, as what lies over it is on that of the scene. Where it follows something unknown, none.
  const totals = useMemo(() => (open ? [] : totalsOf(shown, s, view, k.solo)), [s, open, view, k.solo, shown.map(trackKey).join('\n')]);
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
  useEffect(() => { if (!dragging.current && !keysMoving()) keepSheet(s); }, [s]);

  const host: CurveHost = {
    edits: (op, before, a) => editsOf(op, refs, before as Curve[], a.shapes),
    room: (p, list) => {
      const still = stillOf(list, p);
      return shiftRoom([...p].map(([id, at]) => ({ at: at.filter(a => Math.abs(a - (still.get(id) ?? Infinity)) >= KEY_APART), length: list.find(c => c.id === id)?.length ?? 0, low: open?.low })));
    },
    snap: t => snapFrame(t, false),
    land: (t, { pixels, free, picked, before }) => {
      if (others.current?.before !== before) others.current = { before, at: othersOf(before, picked, view) };
      return snapAt(t, pixels, others.current.at, free);
    },
    moving: () => {
      const m = keysMoving();
      if (!m) return null;
      // The curves as they were when that began, made once for it.
      if (held.current?.of !== m) {
        const before = shown.flatMap(ref => { const t = tracksByKey(m.before).get(trackKey(ref)), c = t && curveOf(t, m.before, open, colourOf.get(trackKey(ref))!); return c ? [c] : []; });
        held.current = { of: m, before, picked: new Map([...m.parts].map(([id, p]) => [id, p.at])), pivots: new Map([...m.parts].map(([id, p]) => [id, p.pivot])) };
      }
      const { before, picked, pivots } = held.current;
      return { before, guide: m.guide, op: { kind: 'move', picked, by: m.by, dv: 0, scale: { times: m.times, pivots } } };
    },
    onMoving: onKeysMoving,
    step: open?.step ?? 1 / frameRate(),
    low: open?.low,
    text: open?.input ? at => inputText(open.input, at) : undefined,
    settled: (op, ok) => {
      if (!ok) return;
      if (op.kind === 'move') {
        // Where the keys moved to, which the scene, if it is not here yet, is about to have.
        const sel: Selection = new Map();
        for (const [id, at] of movedPicks(op, curves)) {
          const ref = refs.get(id);
          if (ref) sel.set(id, { ref, at: at.map(a => +a.toFixed(4)) });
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
    takes: viewKeys,
    menu: (
      <>
        <MenuItem secondaryContent="Ctrl+C" disabled={!k.selected.size} onClick={() => copySelected()}>{tr('keys.copy')}</MenuItem>
        <MenuItem secondaryContent="Ctrl+V" disabled={!hasCopied()} onClick={() => pasteHere(selectedLayer()?.id ?? null)}>{tr('keys.paste')}</MenuItem>
        <MenuItem disabled={!k.selected.size} onClick={() => { const now = scene(); if (now) void alignSelected(keying().selected, now); }}>{tr('keys.align_head')}</MenuItem>
        <ClipItems />
        <MenuDivider />
      </>
    ),
  };

  const others = useRef<{ before: Curve[]; at: number[] } | null>(null), reveal = useRef<Reveal>(null);
  const held = useRef<{ of: object; before: Curve[]; picked: Picked; pivots: Map<string, number> } | null>(null);

  // The menu of the names, which does with clips what the dope sheet's does.
  const [menu, setMenu] = useState<{ x: number; y: number; row: SheetRow | null } | null>(null), [naming, setNaming] = useState('');
  const target = useMemo(() => (menu ? { getBoundingClientRect: () => new DOMRect(menu.x, menu.y, 0, 0) } : null), [menu]);

  /* --- the names --- */
  const [bound, setBound] = useState<Opened | null>(null);
  const name = (row: SheetRow, e: ReactMouseEvent) => {
    // What moves without keys has no curve: pressed, it opens what moves it.
    if (row.ref && row.autos && !row.of.length) return setBound({ ref: row.ref, x: e.clientX, y: e.clientY });
    const how = e.shiftKey ? 'add' : e.ctrlKey || e.metaKey ? 'toggle' : 'only';
    const mine = row.ref && !row.of.length ? [trackKey(row.ref)] : row.of.map(trackKey).filter(key => colourOf.has(key)), was = keying().picked;
    let next: string[];
    if (how === 'only') next = mine.length && mine.every(key => was.includes(key)) && was.every(key => mine.includes(key)) ? [] : mine;
    else if (how === 'add') next = [...new Set([...was, ...mine])];
    else next = mine.every(key => was.includes(key)) ? was.filter(key => !mine.includes(key)) : [...new Set([...was, ...mine])];
    selectSheet(keying().selected, next);
    // A layer's, an effect's or a bone's name selects it on the stage and in the panel too.
    followRow(row);
  };

  return (
    <>
      <TrackNames rows={rows} s={s} open={open} top={top} picked={new Set(k.picked)} colours={colourOf} drawn={new Set(curves.map(c => c.id))} naming={naming} onNaming={setNaming} onName={name} onMenu={(at, row) => setMenu({ ...at, row: row.kind === 'track' ? row : null })} />
      <div ref={area} className="time-keys time-curves" data-own-keys style={{ height: Math.max(rows.length * ROW, height) }}>
        <KeyFields curves={curves} picked={picked} host={host} reveal={reveal} time={!open?.input ? 'seconds' : isShare(open.input) ? 'part' : { text: at => inputText(open.input, at), read: text => readInput(open.input, text) }} className="time-fields" />
        <CurveCanvas curves={curves} totals={totals} reveal={reveal} picked={picked} onPick={pick} view={view} onView={v => onView({ ...view, ...v })} most={most} pad={pad} host={host} length={s.length || 12}
          label={tr('timeline.curves')} style={{ top: top + FIELDS, height: Math.max(0, height - FIELDS) }} onDrag={on => { dragging.current = on; }} />
        {children}
      </div>
      <Menu open={!!menu} onOpenChange={(_, d) => { if (!d.open) setMenu(null); }} positioning={{ target, position: 'below', align: 'start', offset: 2 }}>
        <MenuPopover className="menu"><MenuList><TrackItems row={menu?.row ?? null} onRename={setNaming} /><ClipItems first={!menu?.row?.ref} /></MenuList></MenuPopover>
      </Menu>
      <TrackBinding of={bound} onClose={() => setBound(null)} />
    </>
  );
}

function totalsOf(shown: TrackRef[], s: ProjectScene, view: View, solo: ReadonlySet<string>): Total[] {
  const values = new Map(shown.map(r => [`${r.id}|${r.property}`, r])), out: Total[] = [], heard = { ...heardNow(s), solo };
  for (const { id, property } of values.values()) {
    if (!addedTo(s, id, property).length && !motionsOf(s, id).some(m => m.property === property && (m.kind === 'wave' || m.kind === 'wander'))) continue;
    // One that is nothing but a single track's curve says nothing more than that does.
    const over = addedTo(s, id, property), rest = motionsOf(s, id).filter(m => (m.property === property && m.add !== 'true') || over.some(a => m.property === `${a.id}.weight`));
    const raw = writtenValue({ id, property }, s), { factor } = shownOf({ id, property }, s);
    if (raw === null || /^#/.test(raw) || (over.length === 1 && !rest.length && +raw === 0 && +(over[0].weight ?? 1) === 1)) continue;
    const points: [number, number][] = [];
    for (let x = -2; x <= view.width + 2; x += 2) {
      const t = tOf(view, x), v = t < 0 ? null : resultAt(s, id, property, t, raw, heard);
      if (v) points.push([t, v[0] * factor]);
    }
    if (points.length) out.push({ label: `${holderName(id, s)} · ${propertyName(id, property, s)}`, points });
  }
  return out;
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
    ...(smoothLoops() ? { loop: loopOf(t, s) } : {}),
    keys: plainKeys(t, s).map(k => (shown.factor === 1 ? k : { ...k, v: k.v.map(x => x * shown.factor), ...(k.handles ? { handles: scaled(k.handles, shown.factor) } : {}) })),
    passes: (from, to) => passesIn(run, from, to),
    hold: time => localAt(run, time),
    faint: !!run.main, quiet: silent(t.ref, s, keying().solo),
    first: passesIn(run, 0, Infinity, 1)[0],
    own: run.main || run.open ? 0 : run.length,
  };
}
// The moments of the other keys of these curves than those picked, on the time that shows, in order.
function othersOf(curves: Curve[], picked: Picked, view: { from: number; span: number }): number[] {
  const out = new Set<number>(), to = view.from + view.span;
  for (const c of curves) {
    const mine = picked.get(c.id) ?? [], ats = c.keys.map(k => k.at).filter(a => !mine.some(x => Math.abs(x - a) < KEY_APART));
    for (const p of c.passes(view.from, to)) for (const a of ats) out.add(+timeOf(p, a).toFixed(4));
  }
  return [...out].filter(t => t >= view.from && t <= to).sort((a, b) => a - b);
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
      // The key that closes a loop keeps its time, and is given its value by itself, unless that of the first is.
      const still = stillOf(before, op.picked), free: Picked = new Map(), ends: Edit[] = [];
      for (const [id, at] of op.picked) {
        const end = still.get(id), c = curve(id), mine = end === undefined ? at : at.filter(a => Math.abs(a - end) >= KEY_APART);
        if (mine.length) free.set(id, mine);
        if (end !== undefined && op.dv && c && refs.has(id) && !mine.some(a => Math.abs(a - c.keys[0].at) < KEY_APART))
          for (const a of [c.keys[0].at, end]) ends.push(keySet(refs.get(id)!, { at: a, value: value(id, c.keys[0].v.map(x => x + op.dv)) }));
      }
      const factors = new Set([...free.keys()].map(factor));
      const moves = !free.size ? [] : factors.size <= 1 || op.dv === 0 ? [keysMove(keysOf(free), { by: op.by, value: op.dv / ([...factors][0] ?? 1) })]
        : [...free].map(([id, at]) => keysMove(keysOf(new Map([[id, at]])), { by: op.by, value: op.dv / factor(id) }));
      return [
        ...moves,
        ...ends,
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
