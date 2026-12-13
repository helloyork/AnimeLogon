// A curve editor on a canvas (curves.ts is its model): the values of one or several curves drawn against time, each in
// its colour, on a value axis of their own; keys dragged in time and value, the handles of the keys selected dragged to
// shape the curve. The timeline's curve view (CurveView.tsx) and a particle emitter's curves over a life
// (LifeCurves.tsx) use it, each saying what its keys run along and what edits a change makes (`CurveHost`).
//
// On the canvas: a key is pressed to select it (Shift adds, Ctrl adds or takes away) and dragged to move every key
// selected, on frames and what else `CurveHost` has them land on (Ctrl leaves them off; Shift keeps to the way it goes most). A handle is dragged to shape the
// curve; where the key's two handles are on one line they turn together, unless Alt is held, which breaks them apart.
// Dragged from where there is nothing, a box selects keys; with the middle button, the view moves. A double click on a
// curve adds a key there. The right button eases the keys selected and lines up their handles; F fits the value axis
// to the keys selected, A to every curve. Delete deletes the keys selected, the arrow keys move them a frame (ten with
// Shift). The wheel zooms the value axis (Alt moves along it), Ctrl with it zooms the time, Shift moves along it.
//
// Dragging is drawn straight from the pointer, its edits going to the native side as they can (scene.ts liveEdits),
// never through React's state while it lasts: the whole drag is one step to undo.
import { Menu, MenuDivider, MenuItem, MenuItemRadio, MenuList, MenuPopover } from '@fluentui/react-components';
import {
  useEffect, useImperativeHandle, useLayoutEffect, useMemo, useRef, useState,
  type CSSProperties, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent, type ReactNode, type RefObject,
} from 'react';
import { t as tr, type Key as Words } from '../i18n';
import { cx, NumberInput } from '../ui/controls';
import {
  aligned, applied, curveAt, drawnKeys, fitted, flatOn, gridStep, handleMoved, handlesOf, including, influenceOf, sideSet, spanOf, speedOf, stillOf, stretchOf, turnsTogether,
  type Applied, type CurveKeys, type CurveOp, type Picked, type Point,
} from './curves';
import { drawLater, LATER, sayLater, type Later } from './DopeSheet';
import { edit, liveEdits, type Edit } from './scene';
import { keysAt, movedTo, numbers, timeOf, written, type Key, type Pass } from './sheet';
import { frameRate } from './stageclock';
import type { Press } from './timelinekeys';
import { KEY_APART, type Ease } from './tracks';

// A curve: its keys as written, in its own time, which runs from 0 to `length`; where that time lies on the time shown
// (`passes`, each time it comes round), and the moment of its own it holds at a moment outside them (`hold`). With
// `faint`, what comes after its first run is drawn faintly (the main timeline coming round again). `colour` is what it
// is drawn in; where its values are colours (`colours`), each channel is drawn in its own.
export interface Curve extends CurveKeys {
  colour: string;
  passes: (from: number, to: number) => Pass[];
  hold: (t: number) => number;
  faint?: boolean;
  quiet?: boolean;  // what it says is not heard now (a track that is muted): all of it is drawn faintly
  // Its first run, and how long a run of its own is (0 on the main timeline, or on that of the clip open): keys of it
  // past the time shown are marked at the right edge. Left out where all its time shows.
  first?: Pass;
  own?: number;
  like: string;  // a value as written, which numbers are written as
  low?: number;  // where its own time begins, where that is an input that does not begin at 0
  // What its values are shown in, and with how many places.
  unit?: string;
  digits?: number;
  // What it is shown times: what is written is what is shown divided by it (used by whoever makes the edits).
  factor?: number;
}
// What a value comes to with everything laid over it, drawn behind the curves as a dashed line that nothing takes hold of:
// its points in the time shown, and what it is of.
export interface Total { label: string; points: [number, number][] }
// What uses the editor says what a change is made with and where keys may go.
export interface CurveHost {
  edits: (op: CurveOp, before: CurveKeys[], a: Applied) => Edit[];
  // How far the keys selected may move in time together: from `low` to `high`.
  room: (picked: Picked, curves: Curve[]) => [number, number];
  // The moment a key taken lands on, unless Ctrl is held; and what the arrow keys move keys by.
  snap: (t: number) => number;
  // The same for keys dragged, `pixels` wide a second: where there is more than that to land on, the other keys of
  // `before` than those `picked`, and the playhead. `on` is the moment of what it landed on.
  land?: (t: number, o: { pixels: number; free: boolean; picked: Picked; before: Curve[] }) => { t: number; on: number | null };
  // Keys moved from elsewhere, by the range over the ruler, which are drawn here too; `onMoving` is told of each step.
  moving?: () => { op: Extract<CurveOp, { kind: 'move' }>; before: Curve[]; guide: number | null } | null;
  onMoving?: (f: () => void) => () => void;
  step: number;
  // Where the time shown begins, 0 unless it is an input's that does not; and how a point of an input is said, where the
  // time is not seconds.
  low?: number;
  text?: (at: number) => string;
  // Curves that run along an input: the points of it marked along the bottom, for so many pixels across, and what they say;
  // and where it is now, drawn as a line down over them with a head to take it by, and dragged along the marks too.
  marks?: (pixels: number) => { at: number; text: string }[];
  now?: InputNow;
  // Told once a change is made, or a drag let go of.
  settled?: (op: CurveOp, ok: boolean) => void;
  // Keys of its own; true where it took the key.
  key?: (e: Press) => boolean;
  // Where the keys come from that the curves take, for an editor that takes them where the focus is elsewhere in it too;
  // left out, they are those pressed on the canvas.
  takes?: (takes: (e: Press) => boolean) => () => void;
  // Items of its own at the end of the right button's menu.
  menu?: ReactNode;
}

// Where an input is: null where that is not known. `said` is what the line says, of where it is and the curve's value there;
// `take` puts it somewhere; `on` tells of each change of it, until what it returns is called.
export interface InputNow { at: () => number | null; said: (at: number, v: number) => string; take: (at: number) => void; on: (f: () => void) => () => void }

// How near the pointer must be to a key or a handle, in pixels, to take it; how far it goes before a press drags.
const NEAR = 6;
const DRAG = 3;
// How far from a curve a double click still means it, where several are shown.
const REACH = 24;
// The room above and below the curves.
const EDGE = 8;
// The room under the curves where points along the bottom are marked, and the head of the line where the input is.
const FOOT = 18, HEAD = 10;
export const EASES: [Ease, Words][] = [
  ['auto', 'keys.ease.auto'], ['smooth', 'keys.ease.smooth'], ['in', 'keys.ease.in'], ['out', 'keys.ease.out'], ['linear', 'keys.ease.linear'], ['step', 'keys.ease.step'],
];
// The colours curves are drawn in, one after another.
export const CURVE_COLOURS = ['#4a9df8', '#e8a33a', '#5cc98f', '#d96aa7', '#a07ef0', '#3fc5c9', '#e46b5a', '#b7c44a'];
const CHANNELS = ['#e5484d', '#3dbd6b', '#3f86f5', '#9a9a9a'];

interface KeyHit { kind: 'key'; x: number; y: number; id: string; at: number; i: number; c: number; time: number; pass: Pass }
interface HandleHit { kind: 'handle'; x: number; y: number; id: string; i: number; c: number; side: 'in' | 'out'; pass: Pass }
interface KeyDrag {
  kind: 'keys'; x0: number; y0: number; hit: KeyHit; v0: number; before: Curve[]; room: [number, number]; picked: Picked;
  live: ReturnType<typeof liveEdits> | null; op: CurveOp | null; ending: boolean; guide: number | null;
}
interface HandleDrag { kind: 'handle'; x0: number; y0: number; hit: HandleHit; before: Curve[]; together: boolean; live: ReturnType<typeof liveEdits> | null; op: CurveOp | null }
interface BoxDrag { kind: 'box'; x0: number; y0: number; x1: number; y1: number; how: 'only' | 'add' | 'toggle'; moved: boolean }
interface PanDrag { kind: 'pan'; x0: number; y0: number; lo: number; hi: number; from: number }
type Drag = KeyDrag | HandleDrag | BoxDrag | PanDrag | { kind: 'now' };

// The page's colours a canvas can take: a custom property holds what was written (`color-mix(...)`), so it is set on an
// element nobody sees and read back worked out.
interface Ink { chosen: string; grid: string; zero: string; text: string; said: string; back: string }
function inkOf(el: HTMLElement): Ink {
  const probe = document.createElement('span');
  probe.style.display = 'none';
  el.appendChild(probe);
  const v = (name: string, or: string) => {
    probe.style.color = '';
    probe.style.color = `var(${name}, ${or})`;
    return getComputedStyle(probe).color || or;
  };
  const ink = { chosen: v('--accent', '#4a8af4'), grid: v('--border', 'rgba(127,127,127,.2)'), zero: v('--border-strong', 'rgba(127,127,127,.4)'), text: v('--text-3', '#888'), said: v('--text-1', '#eee'), back: v('--bg-stage', '#111') };
  probe.remove();
  return ink;
}

const near = (a: number, b: number) => Math.abs(a - b) < KEY_APART;
const isPicked = (p: Picked, id: string, at: number) => !!p.get(id)?.some(a => near(a, at));
function picks(p: Picked, keys: { id: string; at: number }[], how: 'only' | 'add' | 'toggle' | 'remove'): Picked {
  const out: Picked = how === 'only' ? new Map() : new Map([...p].map(([k, v]) => [k, [...v]]));
  for (const { id, at } of keys) {
    const was = out.get(id) ?? [], has = was.some(a => near(a, at));
    if (how === 'remove' || (how === 'toggle' && has)) {
      const left = was.filter(a => !near(a, at));
      if (left.length) out.set(id, left);
      else out.delete(id);
    } else if (!has) out.set(id, [...was, at].sort((a, b) => a - b));
  }
  return out;
}
export const pickedCount = (p: Picked) => [...p.values()].reduce((n, v) => n + v.length, 0);

export type Reveal = (id: string, at: number) => void;

const NONE: Total[] = [];
export function CurveCanvas({ curves, totals = NONE, picked, onPick, view, onView, most, pad, host, wheel = 'zoom', length = 0, label, className, style, onDrag, reveal, children }: {
  curves: Curve[];
  totals?: Total[];
  picked: Picked;
  onPick: (p: Picked) => void;
  view: { from: number; span: number };
  onView?: (v: { from: number; span: number }) => void;
  most?: number;
  pad: number;
  host: CurveHost;
  // What the wheel does over it: zoom the values, or, where the page around it scrolls, nothing without Alt.
  wheel?: 'zoom' | 'page';
  // How long the main timeline is, for what the marks of keys further on say.
  length?: number;
  label: string;
  className?: string;
  style?: CSSProperties;
  // Told when a drag of keys or handles begins and when it is over.
  onDrag?: (on: boolean) => void;
  // Brings a key into view, up or down, for the numbers beside it that can put one out of it (KeyFields).
  reveal?: RefObject<Reveal | null>;
  children?: ReactNode;
}) {
  const wrap = useRef<HTMLDivElement>(null), canvas = useRef<HTMLCanvasElement>(null);
  const [size, setSize] = useState({ w: 0, h: 0 });
  const [menu, setMenu] = useState<{ x: number; y: number } | null>(null);
  const drag = useRef<Drag | null>(null), hits = useRef<(KeyHit | HandleHit)[]>([]), later = useRef<Later[]>([]), ink = useRef<Ink | null>(null), frame = useRef(0);
  // The values shown, from `lo` to `hi`; fitted to every curve when the curves shown change.
  const values = useRef<{ lo: number; hi: number } | null>(null);
  const now = useRef({ curves, totals, picked, view, size });
  now.current = { curves, totals, picked, view, size };
  const shownIds = curves.map(c => c.id).join('\n');
  const span = (only?: Picked) => {
    const [lo, hi] = spanOf(now.current.curves, only) ?? [Infinity, -Infinity], all = only ? [] : now.current.totals.flatMap(t => t.points.map(p => p[1]));
    const low = Math.min(lo, ...all), high = Math.max(hi, ...all);
    return fitted(low <= high ? [low, high] : null);
  };
  useEffect(() => { values.current = span(); repaint(); }, [shownIds, totals.map(t => t.label).join('\n')]);
  // Once the page has the curve as the edit left it, which may not have taken the value as it was typed.
  useImperativeHandle(reveal, () => (id, at) => requestAnimationFrame(() => {
    const k = now.current.curves.find(c => c.id === id)?.keys.find(x => near(x.at, at));
    if (!k || !values.current) return;
    values.current = including(values.current, k.v);
    repaint();
  }), []);

  useLayoutEffect(() => {
    const el = wrap.current;
    if (!el) return;
    const measure = () => setSize({ w: el.clientWidth, h: el.clientHeight });
    const ro = new ResizeObserver(measure);
    ro.observe(el);
    measure();
    return () => ro.disconnect();
  }, []);
  useEffect(() => { if (wrap.current) ink.current = inkOf(wrap.current); });
  useEffect(() => {
    const scheme = matchMedia('(prefers-color-scheme: dark)');
    const changed = () => { if (wrap.current) ink.current = inkOf(wrap.current); repaint(); };
    scheme.addEventListener('change', changed);
    return () => scheme.removeEventListener('change', changed);
  }, []);

  /* --- where things are --- */
  const foot = host.marks ? FOOT : EDGE;
  const geometry = () => {
    const { view, size } = now.current, v = values.current ?? { lo: 0, hi: 1 };
    const w = Math.max(1, size.w - 2 * pad), h = Math.max(1, size.h - EDGE - foot);
    return {
      X: (t: number) => pad + ((t - view.from) / view.span) * w,
      T: (x: number) => view.from + ((x - pad) / w) * view.span,
      Y: (value: number) => EDGE + ((v.hi - value) / (v.hi - v.lo)) * h,
      V: (y: number) => v.hi - ((y - EDGE) / h) * (v.hi - v.lo),
      w, h, v,
    };
  };

  /* --- painting --- */
  const paint = () => {
    cancelAnimationFrame(frame.current);
    frame.current = 0;
    const c = canvas.current;
    if (!c || !values.current) return;
    const { picked, size } = now.current, d = drag.current;
    const held = d && (d.kind === 'keys' || d.kind === 'handle') ? d : null, elsewhere = held ? null : host.moving?.() ?? null;
    const op = held?.op ?? elsewhere?.op, from = held?.before ?? elsewhere?.before ?? now.current.curves, live = op ? applied(from, op).after : null;
    // Each curve as it is drawn, which at the end of a loop is not as its keys are written (curves.ts drawnKeys).
    const curves = from.map(x => {
      const cv = live?.has(x.id) ? { ...x, keys: live.get(x.id)! } : x;
      return { ...cv, drawn: drawnKeys(cv) };
    });
    // While keys are dragged, the selection goes with them.
    const sel = op?.kind === 'move' ? movedPicks(op, from) : picked, guide = held ? (held.kind === 'keys' ? held.guide : null) : elsewhere?.guide ?? null;
    const dpr = window.devicePixelRatio || 1, w = size.w, h = size.h;
    if (c.width !== Math.round(w * dpr) || c.height !== Math.round(h * dpr)) {
      c.width = Math.round(w * dpr);
      c.height = Math.round(h * dpr);
    }
    const g = c.getContext('2d')!;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.clearRect(0, 0, w, h);
    const i = ink.current ?? (ink.current = inkOf(wrap.current ?? c));
    const { X, T, Y, v } = geometry(), tFrom = T(-NEAR), tTo = T(w + NEAR);
    hits.current = [];

    // Lines across the values, each numbered at the left.
    const every = gridStep(v.hi - v.lo, h);
    g.font = '10px Segoe UI, sans-serif';
    g.textBaseline = 'bottom';
    for (let n = Math.ceil(v.lo / every); n * every <= v.hi && n - Math.ceil(v.lo / every) < 200; n++) {
      const value = n * every, y = Math.round(Y(value)) + 0.5;
      g.fillStyle = Math.abs(value) < every / 1e6 ? i.zero : i.grid;
      g.fillRect(0, y - 0.5, w, 1);
      g.fillStyle = i.text;
      g.fillText(numberText(value, every), 3, y - 1);
    }

    // Points along the bottom, each with a line up from it.
    const marks = host.marks?.(w - 2 * pad) ?? [];
    if (marks.length) {
      g.fillStyle = i.grid;
      g.fillRect(0, h - FOOT, w, 1);
      for (const m of marks) {
        const x = Math.round(X(m.at)), wide = g.measureText(m.text).width;
        g.fillStyle = i.grid;
        g.fillRect(x, 0, 1, h - FOOT);
        g.fillStyle = i.text;
        g.fillText(m.text, Math.min(w - wide - 2, Math.max(2, x - wide / 2)), h - 3);
      }
    }

    // What values come to, under the curves, each called what it is, one further on than the next.
    let labelAt = pad + 28;
    now.current.totals.forEach(total => {
      g.strokeStyle = g.fillStyle = i.text;
      g.lineWidth = 1.5;
      g.setLineDash([4, 4]);
      g.beginPath();
      total.points.forEach(([t, value], n) => (n ? g.lineTo(X(t), Y(value)) : g.moveTo(X(t), Y(value))));
      g.stroke();
      g.setLineDash([]);
      const called = now.current.totals.length > 1 ? `${tr('track.total')} · ${total.label}` : tr('track.total'), at = total.points.find(p => X(p[0]) >= labelAt);
      if (at) g.fillText(called, labelAt, Math.max(12, Y(at[1]) - 3));
      labelAt += g.measureText(called).width + 24;
    });

    // The curves, the ones with keys selected last, over the others.
    const order = [...curves].sort((a, b) => +!!sel.get(a.id)?.length - +!!sel.get(b.id)?.length);
    for (const cv of order) {
      const width = Math.min(cv.colours ? 4 : 8, Math.max(1, ...cv.keys.map(k => k.v.length)));
      const passes = cv.passes(tFrom, tTo).sort((a, b) => a.start - b.start);
      const mine = sel.get(cv.id) ?? [];
      for (let comp = 0; comp < width; comp++) {
        const colour = cv.colours ? CHANNELS[comp] : cv.colour;
        g.strokeStyle = colour;
        g.lineWidth = mine.length ? 1.75 : 1.25;
        g.setLineDash(!cv.colours && comp > 0 ? [5, 3] : []);
        // Held between its runs, then each run.
        let cursor = tFrom;
        const flat = (a: number, b: number) => {
          if (b <= a) return;
          const y = Y(curveAt(cv.drawn, cv.hold((a + b) / 2), comp));
          g.globalAlpha = cv.quiet ? 0.2 : 0.6;
          g.beginPath();
          g.moveTo(X(a), y);
          g.lineTo(X(b), y);
          g.stroke();
          g.globalAlpha = 1;
        };
        for (const p of passes) {
          flat(cursor, Math.min(p.start, tTo));
          g.globalAlpha = cv.quiet ? 0.3 : cv.faint && p.n > 0 ? 0.4 : 1;
          drawRun(g, cv.drawn, p, comp, X, Y);
          g.globalAlpha = 1;
          cursor = Math.max(cursor, p.end);
        }
        flat(cursor, tTo);
      }
      g.setLineDash([]);

      // Its keys, and the handles of those selected.
      for (const p of passes) {
        const faint = !!cv.faint && p.n > 0;
        cv.keys.forEach((k, n) => {
          const time = timeOf(p, k.at), x = X(time);
          if (x < -NEAR || x > w + NEAR) return;
          const chosen = mine.some(a => near(a, k.at));
          for (let comp = 0; comp < width; comp++) {
            const y = Y(k.v[comp] ?? 0);
            if (chosen && !faint && !cv.colours) {
              const hs = handlesOf(cv.drawn, n, comp);
              for (const side of ['in', 'out'] as const) {
                const at = hs[side];
                if (!at) continue;
                const hx = X(timeOf(p, at.t)), hy = Y(at.v);
                g.strokeStyle = i.text;
                g.lineWidth = 1;
                g.beginPath();
                g.moveTo(x, y);
                g.lineTo(hx, hy);
                g.stroke();
                g.beginPath();
                g.arc(hx, hy, 3.5, 0, Math.PI * 2);
                g.fillStyle = i.back;
                g.fill();
                g.strokeStyle = i.chosen;
                g.stroke();
                hits.current.push({ kind: 'handle', x: hx, y: hy, id: cv.id, i: n, c: comp, side, pass: p });
              }
            }
            g.globalAlpha = faint || cv.quiet ? 0.45 : 1;
            drawKey(g, x, y, k.ease, chosen ? i.chosen : cv.colours ? CHANNELS[comp] : cv.colour, chosen, comp > 0 ? 3.5 : 4.5);
            g.globalAlpha = 1;
            hits.current.push({ kind: 'key', x, y, id: cv.id, at: k.at, i: n, c: comp, time, pass: p });
          }
        });
      }
    }
    // Where keys of a curve's first run lie past what shows, a point at the right edge, as high as the curve goes out
    // there; those of several curves one under another where they would lie together.
    later.current = [];
    const ends: (Later & { colour: string })[] = [];
    for (const cv of curves) {
      const times = cv.first ? cv.keys.map(k => timeOf(cv.first!, k.at)).filter(t => t > T(w)) : [];
      if (!times.length) continue;
      const y = Math.min(h - EDGE, Math.max(EDGE, Y(curveAt(cv.drawn, cv.hold(T(w))))));
      ends.push({ y, count: times.length, last: Math.max(...times), run: cv.own ?? 0, colour: cv.colour });
    }
    ends.sort((a, b) => a.y - b.y);
    ends.forEach((e, n) => { if (n) e.y = Math.max(e.y, ends[n - 1].y + 12); });
    for (let n = ends.length - 1, low = h - EDGE; n >= 0; n--, low -= 12) ends[n].y = Math.min(ends[n].y, low);
    for (const { colour, ...e } of ends) {
      drawLater(g, w - LATER / 2 - 2, e.y, colour);
      later.current.push(e);
    }
    // Where the input is, and the first curve's value there.
    const at = host.now?.at() ?? null;
    if (at !== null && curves.length) {
      const x = Math.min(w - 1, Math.max(0, X(at))), value = curveAt(curves[0].drawn, at), y = Y(value), said = host.now!.said(at, value), wide = g.measureText(said).width + 8;
      g.fillStyle = i.chosen;
      g.fillRect(Math.round(x) - 0.5, 0, 1, h - (marks.length ? FOOT : 0));
      g.beginPath();
      g.moveTo(x - 5, 0);
      g.lineTo(x + 5, 0);
      g.lineTo(x + 5, HEAD - 5);
      g.lineTo(x, HEAD);
      g.lineTo(x - 5, HEAD - 5);
      g.closePath();
      g.fill();
      g.beginPath();
      g.arc(x, y, 3, 0, Math.PI * 2);
      g.fill();
      g.strokeStyle = i.back;
      g.lineWidth = 1;
      g.stroke();
      // On the side there is room on, away from the curve where that is at the top.
      const left = x + 10 + wide > w ? x - 10 - wide : x + 10, top = y < 24 ? Math.min(h - foot - 16, y + 12) : 2;
      g.fillStyle = i.back;
      g.globalAlpha = 0.8;
      g.beginPath();
      g.roundRect(left, top, wide, 15, 3);
      g.fill();
      g.globalAlpha = 1;
      g.fillStyle = i.said;
      g.fillText(said, left + 4, top + 13);
    }
    if (guide !== null) {
      g.fillStyle = i.chosen;
      g.globalAlpha = 0.8;
      g.fillRect(Math.round(X(guide)) - 0.5, 0, 1, h);
      g.globalAlpha = 1;
    }
    if (d?.kind === 'box' && d.moved) {
      g.fillStyle = 'rgba(74,138,244,.15)';
      g.strokeStyle = i.chosen;
      g.lineWidth = 1;
      const x = Math.min(d.x0, d.x1), y = Math.min(d.y0, d.y1), bw = Math.abs(d.x1 - d.x0), bh = Math.abs(d.y1 - d.y0);
      g.fillRect(x, y, bw, bh);
      g.strokeRect(x + 0.5, y + 0.5, bw, bh);
    }
  };
  const repaint = () => { frame.current ||= requestAnimationFrame(paint); };
  useLayoutEffect(paint);
  // For test scripts driving the page through DevTools (compat.ts): where the keys and handles were drawn, in the
  // page's coordinates, the values shown and the marks of keys further on.
  useEffect(() => {
    const c = canvas.current;
    if (c) Object.assign(c, {
      marks: () => {
        const r = c.getBoundingClientRect();
        return hits.current.map(h => ({ ...h, x: h.x + r.left, y: h.y + r.top }));
      },
      shown: () => values.current,
      later: () => later.current,
    });
  }, []);
  useEffect(() => () => cancelAnimationFrame(frame.current), []);
  useEffect(() => host.onMoving?.(() => repaint()), []);
  useEffect(() => host.now?.on(() => repaint()), []);

  /* --- the pointer --- */
  const point = (e: { clientX: number; clientY: number }) => {
    const r = canvas.current!.getBoundingClientRect();
    return { x: e.clientX - r.left, y: e.clientY - r.top };
  };
  // A handle before a key: they lie over keys where they are short.
  const hitAt = (x: number, y: number): KeyHit | HandleHit | null => {
    let best: KeyHit | HandleHit | null = null, d = NEAR + 1;
    for (const h of hits.current) {
      const dd = Math.hypot(h.x - x, h.y - y) - (h.kind === 'handle' ? 1.5 : 0);
      if (dd < d) { d = dd; best = h; }
    }
    return best;
  };
  // The mark of keys further on that is nearest.
  const laterAt = (x: number, y: number): Later | null => {
    if (x < now.current.size.w - LATER - 4) return null;
    let best: Later | null = null;
    for (const l of later.current) if (Math.abs(l.y - y) <= 8 && (!best || Math.abs(l.y - y) < Math.abs(best.y - y))) best = l;
    return best;
  };
  const curveOf = (list: Curve[], id: string) => list.find(c => c.id === id)!;
  // Over what the line of the input is taken by: its head, or the marks along the bottom, where it goes to the pointer.
  const takesNow = (x: number, y: number) => {
    const at = host.now?.at();
    return !!host.now && (y >= now.current.size.h - FOOT || (at != null && y <= HEAD + 2 && Math.abs(geometry().X(at) - x) <= NEAR + 1));
  };
  const putNow = (x: number) => host.now?.take(Math.min(1, Math.max(0, geometry().T(x))));

  const down = (e: ReactPointerEvent<HTMLCanvasElement>) => {
    const c = e.currentTarget;
    c.focus();
    const { x, y } = point(e);
    if (e.button === 1) {
      e.preventDefault();
      const v = values.current!;
      drag.current = { kind: 'pan', x0: x, y0: y, lo: v.lo, hi: v.hi, from: now.current.view.from };
      c.setPointerCapture(e.pointerId);
      return;
    }
    if (e.button !== 0) return;
    if (takesNow(x, y)) {
      drag.current = { kind: 'now' };
      c.setPointerCapture(e.pointerId);
      putNow(x);
      return;
    }
    const further = onView && laterAt(x, y);
    if (further) {
      // Brought into view, from the start, as the dope sheet does.
      const low = host.low ?? 0;
      onView({ from: low, span: Math.min(most ?? Infinity, Math.max(now.current.view.span, (further.last - low) * 1.05)) });
      return;
    }
    const h = hitAt(x, y), sel = now.current.picked;
    if (h?.kind === 'handle') {
      const before = now.current.curves, cv = curveOf(before, h.id);
      drag.current = { kind: 'handle', x0: x, y0: y, hit: h, before, together: turnsTogether(drawnKeys(cv), h.i, h.c, cv.loop), live: null, op: null };
    } else if (h) {
      const chosen = isPicked(sel, h.id, h.at);
      if (e.ctrlKey || e.metaKey) {
        onPick(picks(sel, [{ id: h.id, at: h.at }], chosen ? 'remove' : 'add'));
        return;
      }
      const next = chosen ? sel : picks(sel, [{ id: h.id, at: h.at }], e.shiftKey ? 'add' : 'only');
      if (!chosen) onPick(next);
      const before = now.current.curves, key = curveOf(before, h.id).keys[h.i];
      drag.current = { kind: 'keys', x0: x, y0: y, hit: h, v0: key.v[h.c] ?? 0, before, room: host.room(next, before), picked: next, live: null, op: null, ending: false, guide: null };
    } else {
      drag.current = { kind: 'box', x0: x, y0: y, x1: x, y1: y, how: e.shiftKey ? 'add' : e.ctrlKey || e.metaKey ? 'toggle' : 'only', moved: false };
    }
    c.setPointerCapture(e.pointerId);
  };
  const move = (e: ReactPointerEvent<HTMLCanvasElement>) => {
    const d = drag.current, { x, y } = point(e);
    if (!d) {
      const l = laterAt(x, y), h = hitAt(x, y), c = e.currentTarget, said = l ? sayLater(l, length || 12, host.text) : '';
      c.style.cursor = takesNow(x, y) ? 'ew-resize' : l ? 'pointer' : h?.kind === 'handle' ? 'grab' : h ? 'pointer' : '';
      if (c.title !== said) c.title = said;
      return;
    }
    if (d.kind === 'now') return putNow(x);
    const geo = geometry();
    if (d.kind === 'pan') {
      const per = (d.hi - d.lo) / geo.h, dy = (y - d.y0) * per;
      values.current = { lo: d.lo + dy, hi: d.hi + dy };
      if (onView) {
        const dt = ((x - d.x0) / geo.w) * now.current.view.span;
        onView({ from: Math.max(0, Math.min((most ?? Infinity) - now.current.view.span, d.from - dt)), span: now.current.view.span });
      }
      repaint();
      return;
    }
    if (d.kind === 'box') {
      d.x1 = x;
      d.y1 = y;
      d.moved ||= Math.abs(x - d.x0) > DRAG || Math.abs(y - d.y0) > DRAG;
      repaint();
      return;
    }
    if (!d.live && Math.hypot(x - d.x0, y - d.y0) <= DRAG) return;
    if (d.kind === 'keys') {
      if (d.ending) return;
      const cv = curveOf(d.before, d.hit.id);
      const t = geo.T(x), at = host.land?.(t, { pixels: geo.w / now.current.view.span, free: e.ctrlKey || e.metaKey, picked: d.picked, before: d.before });
      const landed = at ? at.t : e.ctrlKey ? t : host.snap(t);
      let by = Math.min(d.room[1], Math.max(d.room[0], (landed - d.hit.time) * (d.hit.pass.back ? -1 : 1)));
      let dv = cv.colours ? 0 : geo.V(y) - geo.V(d.y0);
      // With Shift, only the way it has gone farther.
      if (e.shiftKey) {
        if (Math.abs(x - d.x0) >= Math.abs(y - d.y0)) dv = 0;
        else by = 0;
      }
      d.guide = by ? at?.on ?? null : null;
      d.op = { kind: 'move', picked: d.picked, by, dv };
    } else {
      const cv = curveOf(d.before, d.hit.id), T = geo.T(x), p = d.hit.pass;
      const to: Point = { t: p.back ? p.end - T : T - p.start, v: geo.V(y) };
      const changes = handleMoved(drawnKeys(cv), d.hit.i, d.hit.side, to, d.hit.c, d.together && !e.altKey, cv.loop);
      d.op = { kind: 'ease', changes: changes.map(({ i, ...shape }) => ({ id: cv.id, at: cv.keys[i].at, ease: 'bezier' as Ease, ...shape })) };
    }
    if (!d.live) onDrag?.(true);
    d.live ??= liveEdits();
    d.live.step(host.edits(d.op, d.before, applied(d.before, d.op)));
    repaint();
  };
  const up = async (e: ReactPointerEvent<HTMLCanvasElement>) => {
    const d = drag.current;
    if (!d) return;
    if (e.currentTarget.hasPointerCapture(e.pointerId)) e.currentTarget.releasePointerCapture(e.pointerId);
    if (d.kind === 'pan' || d.kind === 'now') {
      drag.current = null;
      return;
    }
    if (d.kind === 'box') {
      drag.current = null;
      if (!d.moved) {
        if (d.how === 'only') onPick(new Map());
      } else {
        const x0 = Math.min(d.x0, d.x1), x1 = Math.max(d.x0, d.x1), y0 = Math.min(d.y0, d.y1), y1 = Math.max(d.y0, d.y1);
        const inside = hits.current.filter(h => h.kind === 'key' && h.x >= x0 - 3 && h.x <= x1 + 3 && h.y >= y0 - 3 && h.y <= y1 + 3) as KeyHit[];
        onPick(picks(now.current.picked, inside.map(h => ({ id: h.id, at: h.at })), d.how));
      }
      repaint();
      return;
    }
    if (!d.live || !d.op) {
      drag.current = null;
      // A key pressed and let go of where it was: it alone is selected, unless others were added to.
      if (d.kind === 'keys' && !e.shiftKey && pickedCount(now.current.picked) > 1) onPick(picks(new Map(), [{ id: d.hit.id, at: d.hit.at }], 'only'));
      repaint();
      return;
    }
    if (d.kind === 'keys') d.ending = true;
    d.live.step(host.edits(d.op, d.before, applied(d.before, d.op)));
    const a = await d.live.end();
    const op = d.op;
    drag.current = null;
    onDrag?.(false);
    host.settled?.(op, !!a?.ok);
    repaint();
  };
  const cancel = () => {
    const d = drag.current;
    drag.current = null;
    if (d && (d.kind === 'keys' || d.kind === 'handle') && d.live) {
      d.live.cancel();
      onDrag?.(false);
    }
    repaint();
  };

  // A change made at once: one step to undo.
  const make = async (op: CurveOp) => {
    const list = now.current.curves, a = applied(list, op), edits = host.edits(op, list, a);
    if (!edits.length) return;
    const answer = await edit(edits);
    host.settled?.(op, answer.ok);
  };

  // The timeline lets go of keys once they are gone, so that undo knows what was selected (keying.ts keysAt).
  const remove = () => {
    void make({ kind: 'remove', picked: now.current.picked });
    if (!host.takes) onPick(new Map());
  };

  // A double click adds a key at that moment, as the curve is then: to the one curve shown, wherever it is clicked, and
  // of several to the nearest within reach.
  const double = (e: ReactMouseEvent<HTMLCanvasElement>) => {
    const { x, y } = point(e);
    // A handle often lies on the curve itself, and has no other use for one.
    if (hitAt(x, y)?.kind === 'key' || takesNow(x, y)) return;
    const geo = geometry(), time = e.ctrlKey ? geo.T(x) : host.snap(geo.T(x));
    let best: { cv: Curve; at: number; d: number } | null = null;
    for (const cv of now.current.curves) {
      const p = cv.passes(time, time).find(q => time >= q.start - 1e-6 && time <= q.end + 1e-6);
      if (!p) continue;
      const at = +Math.min(cv.length, Math.max(cv.low ?? 0, p.back ? p.end - time : time - p.start)).toFixed(4);
      const width = cv.colours ? 1 : Math.max(1, ...cv.keys.map(k => k.v.length));
      for (let comp = 0; comp < width; comp++) {
        const dd = cv.colours ? 0 : Math.abs(geo.Y(curveAt(drawnKeys(cv), at, comp)) - y);
        if ((dd <= REACH || now.current.curves.length === 1) && (!best || dd < best.d)) best = { cv, at, d: dd };
      }
    }
    if (!best) return;
    const { cv, at } = best;
    void make({ kind: 'add', id: cv.id, at, v: keysAt(drawnKeys(cv), at), ease: 'auto' }).then(() => onPick(new Map([[cv.id, [at]]])));
  };

  const context = (e: ReactMouseEvent<HTMLCanvasElement>) => {
    e.preventDefault();
    const { x, y } = point(e), h = hitAt(x, y);
    if (h?.kind === 'key' && !isPicked(now.current.picked, h.id, h.at)) onPick(picks(now.current.picked, [{ id: h.id, at: h.at }], 'only'));
    setMenu({ x: e.clientX, y: e.clientY });
  };

  const fit = (only: boolean) => {
    const p = now.current.picked;
    values.current = span(only && pickedCount(p) ? p : undefined);
    repaint();
  };
  // The value axis zoomed by `by` about the value under y.
  const zoomValues = (by: number, y: number) => {
    const geo = geometry(), at = geo.V(y), v = geo.v, span = Math.max(1e-6, (v.hi - v.lo) / by), f = (y - EDGE) / geo.h;
    values.current = { hi: at + f * span, lo: at + f * span - span };
    repaint();
  };
  const onWheel = (e: WheelEvent) => {
    const { x, y } = point(e), geo = geometry(), view = now.current.view;
    if (e.ctrlKey && onView) {
      e.preventDefault();
      const at = geo.T(x), span = Math.min(most ?? Infinity, Math.max(0.1, view.span / Math.exp(-e.deltaY / 400)));
      const from = Math.max(0, at - ((x - pad) / geo.w) * span);
      onView({ from: Math.min(from, Math.max(0, (most ?? Infinity) - span)), span });
    } else if (e.shiftKey && onView && (e.deltaY || e.deltaX)) {
      e.preventDefault();
      const by = ((e.deltaY || e.deltaX) / geo.w) * view.span;
      onView({ from: Math.max(0, Math.min((most ?? Infinity) - view.span, view.from + by)), span: view.span });
    } else if (e.altKey) {
      e.preventDefault();
      const per = (geo.v.hi - geo.v.lo) / geo.h, by = (e.deltaY || e.deltaX) * per * 0.5;
      values.current = { lo: geo.v.lo - by, hi: geo.v.hi - by };
      repaint();
    } else if (wheel === 'zoom' && !e.ctrlKey && !e.shiftKey) {
      e.preventDefault();
      zoomValues(Math.exp(-e.deltaY / 400), y);
    }
  };
  useEffect(() => {
    const el = canvas.current;
    el?.addEventListener('wheel', onWheel, { passive: false });
    return () => el?.removeEventListener('wheel', onWheel);
  });

  /* --- keys --- */
  const key = (e: Press): boolean => {
    const mod = e.ctrlKey || e.metaKey, sel = now.current.picked, low = e.key.toLowerCase();
    if (host.key?.(e)) return true;
    if ((e.key === 'Delete' || e.key === 'Backspace') && sel.size) remove();
    else if (!mod && !e.altKey && low === 'f') fit(true);
    else if (!mod && !e.altKey && low === 'a') fit(false);
    else if (mod && low === 'a') onPick(new Map(now.current.curves.map(c => [c.id, c.keys.map(k => k.at)])));
    else if (e.key === 'Escape' && sel.size) onPick(new Map());
    else if ((e.key === 'ArrowLeft' || e.key === 'ArrowRight') && sel.size && !mod) {
      const want = (e.key === 'ArrowLeft' ? -1 : 1) * (e.shiftKey ? 10 : 1) * host.step, room = host.room(sel, now.current.curves);
      const by = Math.min(room[1], Math.max(room[0], want));
      if (by) void make({ kind: 'move', picked: sel, by, dv: 0 });
    } else return false;
    return true;
  };
  const taking = useRef(key);
  taking.current = key;
  useEffect(() => host.takes?.(e => taking.current(e)), []);

  // What the menu acts on: the keys selected, their ease where they share one.
  const sel = picked, any = sel.size > 0;
  const eases = new Set<string>();
  for (const [id, at] of sel) for (const a of at) eases.add(curves.find(c => c.id === id)?.keys.find(k => near(k.at, a))?.ease ?? 'linear');
  const one = eases.size === 1 ? [...eases][0] : '';
  const easeAll = (ease: Ease) => make({ kind: 'ease', changes: [...sel].flatMap(([id, at]) => at.map(a => ({ id, at: a, ease }))) });
  const alignAll = () => {
    const changes: Extract<CurveOp, { kind: 'ease' }>['changes'] = [];
    for (const [id, at] of sel) {
      const cv = curves.find(c => c.id === id);
      if (!cv || cv.colours) continue;
      for (const a of at) {
        const i = cv.keys.findIndex(k => near(k.at, a));
        // Each in turn, from what the ones before made.
        const keys = drawnKeys({ ...cv, keys: applied([cv], { kind: 'ease', changes: changes.filter(c => c.id === id) }).after.get(id) ?? cv.keys });
        for (const { i: from, ...shape } of aligned(keys, i, 0, cv.loop)) changes.push({ id, at: keys[from].at, ease: 'bezier', ...shape });
      }
    }
    if (changes.length) void make({ kind: 'ease', changes });
  };
  const target = useMemo(() => (menu ? { getBoundingClientRect: () => new DOMRect(menu.x, menu.y, 0, 0) } : null), [menu]);

  return (
    <div ref={wrap} className={cx('curves', className)} style={style}>
      <canvas ref={canvas} tabIndex={0} aria-label={label} style={{ width: size.w, height: size.h }}
        onPointerDown={down} onPointerMove={move} onPointerUp={up} onPointerCancel={cancel}
        onLostPointerCapture={() => { const d = drag.current; if (d && d.kind !== 'keys' && d.kind !== 'handle') cancel(); }}
        onDoubleClick={double} onContextMenu={context}
        onKeyDown={host.takes ? undefined : e => {
          if (!key(e)) return;
          e.preventDefault();
          e.stopPropagation();
        }} />
      {children}
      <Menu open={!!menu} onOpenChange={(_, d) => { if (!d.open) setMenu(null); }} positioning={{ target, position: 'below', align: 'start', offset: 2 }}
        checkedValues={{ ease: one ? [one] : [] }} onCheckedValueChange={(_, d) => { if (any && d.checkedItems[0]) void easeAll(d.checkedItems[0] as Ease); }}>
        <MenuPopover className="menu">
          <MenuList>
            {EASES.map(([ease, words]) => <MenuItemRadio key={ease} name="ease" value={ease} disabled={!any}>{tr(words)}</MenuItemRadio>)}
            {one === 'bezier' && <MenuItemRadio name="ease" value="bezier" disabled>{tr('keys.ease.bezier')}</MenuItemRadio>}
            <MenuDivider />
            <MenuItem disabled={!any} onClick={alignAll}>{tr('curves.align')}</MenuItem>
            <MenuItem secondaryContent="F" onClick={() => fit(true)}>{tr('curves.fit.selected')}</MenuItem>
            <MenuItem secondaryContent="A" onClick={() => fit(false)}>{tr('curves.fit.all')}</MenuItem>
            <MenuDivider />
            {host.menu}
            <MenuItem secondaryContent="Delete" disabled={!any} onClick={remove}>{tr('keys.delete')}</MenuItem>
          </MenuList>
        </MenuPopover>
      </Menu>
    </div>
  );
}

// Keys selected, where a drag of `by` puts them (kept within their curves' runs).
export function movedPicks(op: Extract<CurveOp, { kind: 'move' }>, curves: CurveKeys[]): Picked {
  const out: Picked = new Map(), still = stillOf(curves, op.picked);
  for (const [id, at] of op.picked) {
    const cv = curves.find(c => c.id === id), end = still.get(id);
    out.set(id, at.map(a => (end !== undefined && near(a, end) ? a : movedTo(a, op.by, op.scale?.times ?? 1, op.scale?.pivots.get(id) ?? 0, cv?.length ?? Infinity, cv?.low))));
  }
  return out;
}

// A run of a curve's keys, `p` saying where it lies on the time shown: held at the first key's value before it and at
// the last's after it, each stretch the cubic its ease is (curves.ts stretchOf), a step held and then dropped.
function drawRun(g: CanvasRenderingContext2D, keys: Key[], p: Pass, c: number, X: (t: number) => number, Y: (v: number) => number) {
  if (!keys.length) return;
  const at = (t: number) => X(timeOf(p, t)), L = p.end - p.start;
  const value = (k: Key) => k.v[c] ?? k.v[0] ?? 0;
  g.beginPath();
  g.moveTo(at(0), Y(value(keys[0])));
  g.lineTo(at(keys[0].at), Y(value(keys[0])));
  for (let n = 0; n + 1 < keys.length; n++) {
    const a = keys[n], b = keys[n + 1];
    if (a.ease === 'step') {
      g.lineTo(at(b.at), Y(value(a)));
      g.lineTo(at(b.at), Y(value(b)));
      continue;
    }
    const q = stretchOf(keys, n, c);
    if (!q) { g.lineTo(at(b.at), Y(value(b))); continue; }
    g.bezierCurveTo(at(q[1].t), Y(q[1].v), at(q[2].t), Y(q[2].v), at(b.at), Y(value(b)));
  }
  g.lineTo(at(L), Y(value(keys[keys.length - 1])));
  g.stroke();
}

// A key's mark, by how the curve runs from it, as the dope sheet draws it: a circle for an automatic ease, a square for
// a step, a rounded diamond for the other curves, a diamond for a straight line.
function drawKey(g: CanvasRenderingContext2D, x: number, y: number, ease: string, colour: string, chosen: boolean, r: number) {
  g.beginPath();
  if (ease === 'auto') g.arc(x, y, r - 0.5, 0, Math.PI * 2);
  else if (ease === 'step') g.rect(x - r + 1, y - r + 1, 2 * r - 2, 2 * r - 2);
  else if (ease === 'linear') { g.moveTo(x, y - r); g.lineTo(x + r, y); g.lineTo(x, y + r); g.lineTo(x - r, y); g.closePath(); }
  else { g.save(); g.translate(x, y); g.rotate(Math.PI / 4); g.roundRect(-r * 0.72, -r * 0.72, r * 1.44, r * 1.44, 2); g.restore(); }
  g.fillStyle = colour;
  g.fill();
  if (chosen) {
    g.strokeStyle = '#ffffff';
    g.lineWidth = 1.5;
    g.stroke();
  }
}
// A number on the value axis, as many places as the lines are apart.
function numberText(v: number, every: number): string {
  const places = Math.max(0, Math.min(6, -Math.floor(Math.log10(every) + 1e-9)));
  return (+v.toFixed(places)).toString();
}

/* --- the key selected, as numbers --- */
// The one key selected: its time and value, and each of its handles' influence and speed, typed in. `time` says how a
// time is shown: in seconds, as a part of a whole (a particle's life, in per cent), or in words of its own (the time of
// day), and what those typed stand for; `label` is what that is called where it is no time. Without `sides`, its handles are
// left to the curve; `children` come after the numbers.
// What a value typed puts out of view, the canvas brings back into it (`reveal`).
export function KeyFields({ curves, picked, host, reveal, time, sides: shaped = true, className, children }: {
  curves: Curve[]; picked: Picked; host: CurveHost; reveal: RefObject<Reveal | null>; time: 'seconds' | 'part' | { text: (at: number) => string; read: (text: string) => number | null; label?: string }; sides?: boolean; className?: string; children?: ReactNode;
}) {
  const one = pickedCount(picked) === 1 ? [...picked].find(([, at]) => at.length)! : null;
  const cv = one ? curves.find(c => c.id === one[0]) : undefined, i = cv && one ? cv.keys.findIndex(k => near(k.at, one[1][0])) : -1;
  const k = cv && i >= 0 ? cv.keys[i] : null, drawn = cv ? drawnKeys(cv) : [];
  const make = async (op: CurveOp) => {
    if (!cv) return;
    const a = applied(curves, op), edits = host.edits(op, curves, a);
    if (!edits.length) return;
    const answer = await edit(edits);
    host.settled?.(op, answer.ok);
    if (answer.ok && op.kind === 'value') reveal.current?.(op.id, op.at);
  };
  const part = time === 'part', scale = part ? 100 : 1, words = typeof time === 'object' ? time : null;
  // The key taken to a moment typed.
  const timed = (to: number) => {
    if (!cv || !k) return;
    const room = host.room(new Map([[cv.id, [k.at]]]), curves), by = Math.min(room[1], Math.max(room[0], to - k.at));
    if (by) void make({ kind: 'move', picked: new Map([[cv.id, [k.at]]]), by, dv: 0 });
  };
  const side = (s: 'in' | 'out') => {
    if (!cv || !k || cv.colours) return null;
    const influence = influenceOf(drawn, i, s), speed = speedOf(drawn, i, s);
    if (influence === null || speed === null) return null;
    return { influence, speed: Number.isFinite(speed) ? speed : Math.sign(speed) * 99999, flat: flatOn(drawn, i, s) };
  };
  const setSide = (s: 'in' | 'out', set: { influence?: number; speed?: number }) => {
    if (!cv) return;
    const c = sideSet(drawn, i, s, 0, set);
    if (!c) return;
    const { i: from, ...shape } = c;
    void make({ kind: 'ease', changes: [{ id: cv.id, at: cv.keys[from].at, ease: 'bezier', ...shape }] });
  };
  const sides = shaped ? (['in', 'out'] as const).map(s => [s, side(s)] as const) : [];
  const id = 'curve-key', called = words?.label ?? tr('curves.time');
  const single = !!k && !cv!.colours && k.v.length === 1;
  return (
    <div className={cx('curve-fields', className)} aria-disabled={!k || undefined}>
      <span className="curve-field">
        <span className="curve-label">{called}</span>
        {words ? (
          <TextValue key={`${cv?.id}@${k?.at}`} value={k ? words.text(k.at) : ''} label={called} onCommit={text => { const to = words.read(text); if (to !== null) timed(to); }} />
        ) : <NumberInput id={id + '-time'} label={tr('curves.time')} value={k ? k.at * scale : 0} min={0} max={(cv?.length ?? 1) * scale} step={part ? 1 : 1 / frameRate()} digits={part ? 1 : 2}
          unit={part ? '%' : tr('unit.seconds')} onCommit={v => timed(v / scale)} />}
      </span>
      <span className="curve-field">
        <span className="curve-label">{tr('curves.value')}</span>
        {single || !k ? (
          <NumberInput id={id + '-value'} label={tr('curves.value')} value={k ? k.v[0] : 0} min={-99999} max={99999} step={10 ** -(cv?.digits ?? 2)} digits={cv?.digits ?? 2} unit={cv?.unit}
            onCommit={v => { if (cv && k) void make({ kind: 'value', id: cv.id, at: k.at, v: [v] }); }} />
        ) : (
          <TextValue key={`${cv!.id}@${k.at}`} value={written(k.v, cv!.like)} label={tr('curves.value')}
            onCommit={text => { if (cv && k) void make({ kind: 'value', id: cv.id, at: k.at, v: numbers(text) }); }} />
        )}
      </span>
      {sides.map(([s, h]) => (
        <span key={s} className={cx('curve-field', !h && 'off')}>
          <span className="curve-label">{tr(s === 'in' ? 'curves.in' : 'curves.out')}</span>
          <NumberInput id={`${id}-${s}-influence`} label={tr(s === 'in' ? 'curves.in.influence' : 'curves.out.influence')} value={h ? h.influence * 100 : 0} min={0} max={100} step={1} digits={0} unit="%"
            onCommit={v => { if (h) setSide(s, { influence: v / 100, speed: h.speed }); }} />
          <NumberInput id={`${id}-${s}-speed`} label={tr(s === 'in' ? 'curves.in.speed' : 'curves.out.speed')} value={h ? h.speed / scale : 0} min={-99999} max={99999} step={0.01} digits={2}
            unit={words ? undefined : part ? tr('curves.per_percent') : tr('curves.per_second')} onCommit={v => { if (h && !h.flat) setSide(s, { speed: v * scale }); }} />
        </span>
      ))}
      {children}
    </div>
  );
}

// A value of several numbers, or a colour, typed as it is written.
export function TextValue({ value, label, onCommit }: { value: string; label: string; onCommit: (text: string) => void }) {
  const [text, setText] = useState<string | null>(null);
  const done = () => {
    if (text !== null && text.trim() && text !== value) onCommit(text.trim());
    setText(null);
  };
  return (
    <label className="field sm">
      <input aria-label={label} value={text ?? value} style={{ width: '9ch' }} onFocus={e => e.currentTarget.select()} onChange={e => setText(e.currentTarget.value)} onBlur={done}
        onKeyDown={e => {
          if (e.key === 'Enter') done();
          else if (e.key === 'Escape') { setText(null); e.currentTarget.blur(); }
        }} />
    </label>
  );
}

// Keys selected that no longer are where they were let go of; the rest follow where `moved` says they went.
export function keptPicks(p: Picked, curves: CurveKeys[], moved: (id: string, at: number) => number = (_, a) => a): Picked {
  const out: Picked = new Map();
  for (const [id, at] of p) {
    const keys = curves.find(c => c.id === id)?.keys;
    if (!keys) continue;
    const kept = at.map(a => moved(id, a)).map(a => keys.find(k => Math.abs(k.at - a) < 0.002)?.at).filter((a): a is number => a !== undefined);
    if (kept.length) out.set(id, [...new Set(kept)].sort((a, b) => a - b));
  }
  return out;
}

