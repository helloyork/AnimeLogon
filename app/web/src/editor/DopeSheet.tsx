// The dope sheet: under the timeline's ruler, a row for each track of keys (sheet.ts sheetRows), grouped by
// layer, effect and bone, whose rows show every key under them in one line. The names are a column of their own; the
// keys are drawn on a canvas, and dragging them is drawn there straight from the pointer, the edits going to the
// native side as they can (scene.ts liveEdits) and never through React's state while the drag lasts.
//
// On the canvas: a key is pressed to select it (Shift adds, Ctrl adds or takes away), dragged to move every key
// selected (landing as snapping.ts says; Ctrl leaves that off), dragged with Shift to scale them about the playhead;
// dragged from where there is no key, a box selects the keys in it, further down or up as the pointer goes past the
// edge. A double click on a track adds a key there. The right button eases the keys selected, copies, pastes, takes them
// to the playhead and deletes them; Delete deletes them, Ctrl+A selects every key of the tracks listed, Ctrl+C and Ctrl+V
// copy them and paste them at the playhead, the arrow keys move them a frame (ten with Shift). Ctrl with the wheel zooms about the pointer, Shift
// with it goes along the time.
//
// On the main timeline a clip is a block each time it plays, with its keys in it where there is room for them. A block is
// pressed to pick its track, and opened by a double click; its first run's end is dragged to change the clip's length,
// spreading its keys with it (Alt keeps them where they are). A clip that follows an input is one block across the row.
// What moves a value without keys (a wave, the sound, data, a sway) is a bar across its row that says what it is; pressed,
// it opens what the value is bound to (TrackBinding.tsx).
//
// With a clip open (clipview.ts) the rows are the tracks in it, and its keys lie on its own time.
import { Menu, MenuDivider, MenuItem, MenuItemRadio, MenuList, MenuPopover } from '@fluentui/react-components';
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent, type ReactNode } from 'react';
import { t as tr, tn, type Key } from '../i18n';
import { getState } from '../store';
import type { ProjectScene } from '../types';
import {
  isInput, isSelected, keysOfSelection, lieOf, passesIn, selectKeys, silent, timeOf, trackKey, tracksByKey, tOf, valueAlong, xOf,
  type Open, type Pass, type Run, type SheetRow, type View,
} from './sheet';
import { TrackItems } from './AddedTracks';
import { clipColour, ClipItems, rowTracks } from './ClipBar';
import { headNow, inputText, openClip } from './clipview';
import { alignSelected, keysMoving, movedAt, moveSelected, onKeysMoving, otherKeys, shiftSelected } from './keydrag';
import { clipName, inputName } from './keyframes';
import { copySelected, hasCopied, keepSheet, keyTracks, keying, newEase, pasteHere, selectSheet, setShownTracks, useKeying } from './keying';
import { closingAt, lengthSet, plainKeys, useSmoothLoops } from './loops';
import { edit, scene, selectedLayer } from './scene';
import { snapAt, snapFrame } from './snapping';
import { frameRate } from './stageclock';
import { TrackBinding, type Opened } from './TrackBinding';
import { followRow, ROW, TrackNames } from './TrackNames';
import { autosText } from './trackvalue';
import { keyRemove, keysEase, keySet, type Ease, type TrackRef } from './tracks';

// The room left at either end of the time, as the ruler leaves it.
export const PAD = 12;
// How near the pointer must be to a key, in pixels, to take it.
const NEAR = 6;
// How far the pointer goes before a press becomes a drag.
const DRAG = 3;
const EASES: [Ease, Key][] = [['auto', 'keys.ease.auto'], ['smooth', 'keys.ease.smooth'], ['linear', 'keys.ease.linear'], ['step', 'keys.ease.step']];

// A key drawn, where it is on the canvas (without the scroll), and the keys of tracks it stands for: one on a track's
// row, all those at that moment on a layer's or an effect's.
interface Hit { x: number; y: number; time: number; keys: { ref: TrackRef; at: number }[]; pass: Pass | null }
// A clip's end, which is dragged.
interface End { x: number; y: number; clip: string; pass: Pass; run: Run }
// A clip's block, or the one of a clip that follows an input: pressed it picks its track, double-clicked it opens.
interface Block { x0: number; x1: number; y: number; clip: string; n?: number; ref: TrackRef }
// The bar of what moves a value without keys.
interface Bar { x0: number; x1: number; y: number; ref: TrackRef }
// The least room, in pixels, a block has to have for its keys to show in it: for each, and for any.
const KEY_ROOM = 7, KEYS_ROOM = 26;
// At a row's right end, where keys of its first run lie past what shows: how many, the last one's moment, and the
// longest run they are in, which may be longer than the main timeline (keys on the main timeline lie within it).
export interface Later { y: number; count: number; last: number; run: number }
// How wide the mark of keys further on is, and the room it takes hold of.
export const LATER = 14;
// What is said over it: where the keys are, and of a run longer than the main timeline, `length` long, that it plays
// through on the lock screen though the Editor's loop comes round before.
// Along an input the last is said as `text` says it: a time of day, a part of the way.
export function sayLater(l: Later, length: number, text?: (at: number) => string) {
  if (text) return tn('timeline.later.input', l.count, { at: text(l.last) });
  const seconds = (t: number) => +t.toFixed(2);
  return l.run > length ? tn('timeline.later.run', l.count, { at: seconds(l.last), run: seconds(l.run), length: seconds(length) })
    : tn('timeline.later', l.count, { at: seconds(l.last) });
}
// The mark: a point to the right about (x, y), in the colour of the keys it stands for.
export function drawLater(g: CanvasRenderingContext2D, x: number, y: number, colour: string) {
  g.fillStyle = colour;
  g.beginPath();
  g.moveTo(x - 4, y - 5);
  g.lineTo(x + 4, y);
  g.lineTo(x - 4, y + 5);
  g.closePath();
  g.fill();
}

interface KeyDrag {
  kind: 'keys';
  x0: number;
  t0: number;            // the moment of the key taken
  back: boolean;         // taken where its run goes back
  scale: boolean;        // with Shift: scaled about the playhead
  playhead: number;      // where the playhead is on what shows
  hand: ReturnType<typeof moveSelected>;
  others: number[] | null;  // the moments it may land on, of keys that stay
  begun: boolean;
  ending: boolean;
}
interface BoxDrag { kind: 'box'; x0: number; y0: number; x1: number; y1: number; how: 'only' | 'add' | 'toggle'; moved: boolean; block: Block | null; bar: Bar | null; pointer: { clientX: number; clientY: number } }
// How near the bottom of the rows, in pixels, a box scrolls them; half as near the top, where a box often begins.
const EDGE = 16;
interface EndDrag { kind: 'end'; x0: number; end: End; length: number; moved: boolean }
type Drag = KeyDrag | BoxDrag | EndDrag;

// The colours of what is drawn, as the page's theme has them.
interface Ink { key: string; chosen: string; summary: string; line: string; band: string; part: string; grid: string; text: string; under: string }
// A custom property holds what was written (`color-mix(...)`, `var(...)`), which a canvas does not take; a colour set
// from it on an element nobody sees comes back worked out.
function inkOf(el: HTMLElement): Ink {
  const probe = document.createElement('span');
  probe.style.display = 'none';
  el.appendChild(probe);
  const css = getComputedStyle(probe), v = (name: string) => {
    probe.style.color = '';
    probe.style.color = `var(${name})`;
    return getComputedStyle(el).getPropertyValue(name).trim() ? css.color : '';
  };
  const ink = {
    key: v('--key') || '#e8a33a', chosen: v('--accent') || '#4a8af4', summary: v('--text-3') || '#888', line: v('--key-line') || 'rgba(232,163,58,.5)',
    band: v('--row-holder') || 'rgba(127,127,127,.12)', part: v('--row-part') || 'rgba(127,127,127,.06)', grid: v('--border') || 'rgba(127,127,127,.2)', text: v('--text-2') || '#aaa', under: v('--bg-stage') || '#181818', 
  };
  probe.remove();
  return ink;
}

// It lies in what scrolls the names and the keys together, whose top `top` pixels the ruler covers; `children` lie over
// the keys (the playhead and the marks that run down through them).
export function DopeSheet({ top, rows, view, s, open, onView, most, children }: {
  top: number; rows: SheetRow[]; view: View; s: ProjectScene; open: Open | null; onView: (v: View) => void; most: number; children?: ReactNode;
}) {
  const k = useKeying();
  const area = useRef<HTMLDivElement>(null), canvas = useRef<HTMLCanvasElement>(null);
  // What scrolls: the keys' parent, found once they are there (a parent's ref is not set yet when its children's
  // layout effects run).
  const scroller = useRef<HTMLElement | null>(null);
  const [size, setSize] = useState({ w: 0, h: 0 });
  const [menu, setMenu] = useState<{ x: number; y: number; row: SheetRow | null } | null>(null), [naming, setNaming] = useState('');
  const [bound, setBound] = useState<Opened | null>(null);
  const drag = useRef<Drag | null>(null), hits = useRef<Hit[]>([]), ends = useRef<End[]>([]), blocks = useRef<Block[]>([]), bars = useRef<Bar[]>([]), later = useRef<Later[]>([]), ink = useRef<Ink | null>(null), frame = useRef(0);
  // What painting reads: the latest of everything, whatever render it came with.
  const now = useRef({ rows, view, s, open, sel: k.selected, solo: k.solo, size });
  now.current = { rows, view, s, open, sel: k.selected, solo: k.solo, size };
  useSmoothLoops();
  setShownTracks(rows.flatMap(r => (r.kind === 'track' ? r.of : [])));

  useLayoutEffect(() => {
    const a = area.current, el = (scroller.current = a?.parentElement ?? null);
    if (!el || !a) return;
    const measure = () => setSize({ w: a.clientWidth, h: Math.max(0, el.clientHeight - top) });
    const ro = new ResizeObserver(measure);
    ro.observe(el);
    ro.observe(a);
    measure();
    const scrolled = () => repaint();
    el.addEventListener('scroll', scrolled);
    return () => { ro.disconnect(); el.removeEventListener('scroll', scrolled); };
  }, [top]);
  // The theme's colours, read again whenever the page is drawn anew and when Windows goes light or dark.
  useEffect(() => { if (area.current) ink.current = inkOf(area.current); });
  useEffect(() => {
    const scheme = matchMedia('(prefers-color-scheme: dark)');
    const changed = () => { if (area.current) ink.current = inkOf(area.current); repaint(); };
    scheme.addEventListener('change', changed);
    return () => scheme.removeEventListener('change', changed);
  }, []);
  // Keys selected that are gone are let go of; while a drag lasts or settles, what it moved is followed by the drag.
  useEffect(() => { if (!keysMoving()) keepSheet(s); }, [s]);
  useEffect(() => onKeysMoving(() => repaint()), []);

  /* --- painting --- */
  const paint = () => {
    cancelAnimationFrame(frame.current);
    frame.current = 0;
    const c = canvas.current, el = scroller.current;
    if (!c || !el) return;
    const { rows, view, open, sel, size } = now.current, d = drag.current;
    // Keys moved along the time, here or by the range over the ruler: drawn from the scene as that began.
    const moving = keysMoving(), s = moving?.before ?? now.current.s, all = tracksByKey(s);
    const dpr = window.devicePixelRatio || 1, w = size.w, h = size.h;
    if (c.width !== Math.round(w * dpr) || c.height !== Math.round(h * dpr)) {
      c.width = Math.round(w * dpr);
      c.height = Math.round(h * dpr);
    }
    const g = c.getContext('2d')!;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.clearRect(0, 0, w, h);
    const i = ink.current ?? (ink.current = inkOf(area.current ?? c));
    const top = el.scrollTop, X = (t: number) => PAD + xOf(view, t), tFrom = tOf(view, -PAD - NEAR), tTo = tOf(view, w);
    hits.current = [];
    ends.current = [];
    blocks.current = [];
    bars.current = [];
    later.current = [];
    // What is selected, by track and by the key's time to a tenth of a millisecond (as the native side writes them).
    const chosenAt = new Map([...sel].map(([key, v]) => [key, new Set(v.at.map(a => Math.round(a * 1e4)))]));
    const isChosen = (ref: TrackRef, a: number) => !!chosenAt.get(trackKey(ref))?.has(Math.round(a * 1e4));
    // The rows that show.
    const first = Math.max(0, Math.floor(top / ROW)), last = Math.min(rows.length - 1, Math.floor((top + h) / ROW));
    for (let r = first; r <= last; r++) {
      const row = rows[r], y = r * ROW - top, mid = y + ROW / 2;
      if (row.kind !== 'track') {
        g.fillStyle = row.kind === 'holder' ? i.band : i.part;
        g.fillRect(0, y, w, ROW);
      }
      g.fillStyle = i.grid;
      g.fillRect(0, y + ROW - 1, w, 1);
      // What moves it without keys, to the end of what the timeline shows; of what is folded, or a layer, a line.
      const until = X(open ? open.high : s.length || 12);
      if (row.autos && row.ref) {
        drawBar(g, i, PAD, until, y);
        bars.current.push({ x0: PAD, x1: until, y: mid + top, ref: row.ref });
      } else if (row.auto && !row.open) {
        g.fillStyle = i.chosen;
        g.globalAlpha = 0.35;
        g.fillRect(Math.max(0, X(0)), mid - 1, Math.max(0, Math.min(w, until) - Math.max(0, X(0))), 2);
        g.globalAlpha = 1;
      }
      // Every key under it, one mark for each moment; and those of its first run that lie past what shows.
      const marks = new Map<number, Hit>();
      const further: Later = { y: mid + top, count: 0, last: 0, run: 0 };
      for (const ref of row.of) {
        const t = all.get(trackKey(ref));
        if (!t) continue;
        const along = lieOf(t, s, open), clip = t.motion.clip ?? '';
        if (isInput(along)) {
          if (row.kind !== 'track') continue;
          drawInput(g, i, clip ? `${clipName(clip, s)} · ${inputName(along.input, s)}` : undefined, along.input, clip ? clipColour(s, clip) : '', y, w, s);
          if (clip) blocks.current.push({ x0: PAD, x1: w - PAD, y: mid + top, clip, ref });
          continue;
        }
        const key = trackKey(ref), mine = moving?.parts.has(key), keys = plainKeys(t, s), passes = passesIn(along, tFrom, tTo);
        // A key that closes a loop leaves one like it there as it is taken away.
        const closing = mine && !moving!.still.has(key) ? closingAt(t, s) : null, copy = closing !== null && movedAt(moving!, key, closing) !== null ? keys.at(-1)! : null;
        const firstRun = passesIn(along, 0, Infinity, 1)[0];
        if (firstRun) for (const x of keys) {
          const time = timeOf(firstRun, x.at);
          if (time <= tTo) continue;
          further.count++;
          further.last = Math.max(further.last, time);
          if (!along.main && !along.open) further.run = Math.max(further.run, along.length);
        }
        // Its keys show in a block where each has room; of a narrow one, the block alone says when it plays.
        let shows = true;
        if (row.kind === 'track' && !along.main && !along.open) {
          // The clip's (or its own) run, each time it comes round; a bounce's way back joins its way there.
          const colour = clip ? clipColour(s, clip) : i.summary, wide = X(along.length) - X(0), tall = ROW - 7;
          shows = wide >= Math.max(KEYS_ROOM, keys.length * KEY_ROOM);
          for (const p of passes) {
            const x0 = X(p.start), x1 = Math.max(x0 + 2, X(p.end)), r = Math.min(3, (x1 - x0) / 2), bounce = along.repeat === 'bounce';
            g.beginPath();
            g.roundRect(x0, y + 3, x1 - x0, tall, !bounce ? r : p.back ? [0, r, r, 0] : [r, 0, 0, r]);
            g.fillStyle = colour;
            g.globalAlpha = p.back ? 0.22 : 0.38;
            g.fill();
            g.globalAlpha = 0.9;
            g.strokeStyle = colour;
            g.lineWidth = 1;
            if (x1 - x0 > 3) g.stroke();
            g.globalAlpha = 1;
            if (clip) blocks.current.push({ x0, x1, y: mid + top, clip, n: p.n, ref });
            if (p.n === 0 && !p.back && clip) ends.current.push({ x: x1, y: mid, clip, pass: p, run: along });
          }
        }
        if (shows || row.kind !== 'track') for (const p of passes) {
          const faint = along.main && p.n > 0;
          let lastX = NaN, lastV: number[] | null = null;
          const placed = keys.map(x => ({ key: x, time: timeOf(p, (mine ? movedAt(moving!, key, x.at) : null) ?? x.at) }));
          if (copy) placed.push({ key: copy, time: timeOf(p, copy.at) });
          if (mine) placed.sort((a, b) => a.time - b.time);
          for (const { key, time } of placed) {
            const x = X(time);
            if (row.kind === 'track') {
              // A line from the key before where the value changes between them.
              if (lastV && key.v.some((v, n) => Math.abs(v - (lastV![n] ?? 0)) > 1e-9)) {
                g.fillStyle = i.line;
                g.globalAlpha = faint ? 0.4 : 1;
                g.fillRect(Math.min(lastX, x), mid - 1, Math.abs(x - lastX), 2);
                g.globalAlpha = 1;
              }
              lastX = x;
              lastV = key.v;
            }
            if (x < -NEAR || x > w + NEAR) continue;
            const bucket = Math.round(x);
            let m = marks.get(bucket);
            if (!m) marks.set(bucket, m = { x, y: mid, time, keys: [], pass: row.kind === 'track' ? p : null });
            m.keys.push({ ref: t.ref, at: key.at });
            (m as Hit & { ease?: string; faint?: boolean }).ease ??= key.ease;
            (m as Hit & { faint?: boolean }).faint ??= faint;
          }
        }
      }
      for (const m of marks.values()) {
        const chosen = m.keys.every(x => isChosen(x.ref, x.at));
        const faint = (m as Hit & { faint?: boolean }).faint;
        g.globalAlpha = faint ? 0.45 : 1;
        if (row.kind === 'track') drawKey(g, m.x, m.y, (m as Hit & { ease?: string }).ease ?? 'linear', chosen ? i.chosen : i.key, chosen);
        else drawKey(g, m.x, m.y, 'linear', chosen ? i.chosen : i.summary, chosen, 4);
        g.globalAlpha = 1;
        hits.current.push({ ...m, y: m.y + top });
      }
      // What the bar says, where keys leave the most room for it.
      if (row.autos && row.ref) sayBar(g, i, autosText(row.autos, row.ref, s), Math.max(PAD, 0), Math.min(w - (further.count ? LATER : 0), until), mid, [...marks.values()].map(m => m.x));
      if (further.count) {
        drawLater(g, w - LATER / 2 - 2, mid, row.kind === 'track' ? i.key : i.summary);
        later.current.push(further);
      }
      // What is muted, and what one played alone leaves out, shows faintly; its weight with it.
      if (row.ref && silent(row.ref, s, now.current.solo)) {
        g.fillStyle = i.under;
        g.globalAlpha = 0.6;
        g.fillRect(0, y, w, ROW - 1);
        g.globalAlpha = 1;
      }
    }
    // What the keys dragged have landed on.
    if (moving?.guide != null) {
      g.fillStyle = i.chosen;
      g.globalAlpha = 0.8;
      g.fillRect(Math.round(X(moving.guide)) - 0.5, 0, 1, h);
      g.globalAlpha = 1;
    }
    // A clip's end dragged: where it would be.
    if (d?.kind === 'end' && d.moved) {
      const x = X(d.end.pass.start + d.length);
      g.fillStyle = i.chosen;
      g.fillRect(x - 1, d.end.y - top - ROW / 2 + 2, 2, ROW - 4);
    }
    if (d?.kind === 'box' && d.moved) {
      g.fillStyle = 'rgba(74,138,244,.15)';
      g.strokeStyle = i.chosen;
      g.lineWidth = 1;
      const x = Math.min(d.x0, d.x1), y = Math.min(d.y0, d.y1) - top, bw = Math.abs(d.x1 - d.x0), bh = Math.abs(d.y1 - d.y0);
      g.fillRect(x, y, bw, bh);
      g.strokeRect(x + 0.5, y + 0.5, bw, bh);
    }
  };
  const repaint = () => { frame.current ||= requestAnimationFrame(paint); };
  useLayoutEffect(paint);
  useEffect(() => () => cancelAnimationFrame(frame.current), []);

  /* --- the pointer --- */
  const point = (e: { clientX: number; clientY: number }) => {
    const r = canvas.current!.getBoundingClientRect();
    return { x: e.clientX - r.left, y: e.clientY - r.top + scroller.current!.scrollTop };
  };
  const hitAt = (x: number, y: number): Hit | null => {
    let best: Hit | null = null, d = NEAR + 1;
    for (const h of hits.current) {
      if (Math.abs(h.y - y) > ROW / 2) continue;
      const dx = Math.abs(h.x - x);
      if (dx < d) { d = dx; best = h; }
    }
    return best;
  };
  const blockAt = (x: number, y: number) => blocks.current.find(b => x >= b.x0 - 2 && x <= b.x1 + 2 && Math.abs(b.y - y) <= ROW / 2) ?? null;
  const barAt = (x: number, y: number) => bars.current.find(b => x >= b.x0 && x <= b.x1 && Math.abs(b.y - y) <= ROW / 2) ?? null;
  const laterAt = (x: number, y: number) => (x >= now.current.size.w - LATER - 4 ? later.current.find(l => Math.abs(l.y - y) <= ROW / 2) ?? null : null);
  const sayAt = (x: number, y: number) => {
    const l = laterAt(x, y);
    const { s, open } = now.current;
    return l ? sayLater(l, s.length || 12, open?.input ? at => inputText(open.input, at) : undefined) : '';
  };
  const endAt = (x: number, y: number) => ends.current.find(e => Math.abs(e.x - x) <= 4 && Math.abs(e.y + scroller.current!.scrollTop - y) <= ROW / 2) ?? null;
  const timeAtX = (x: number) => tOf(now.current.view, x - PAD);

  const down = (e: ReactPointerEvent<HTMLCanvasElement>) => {
    if (e.button !== 0) return;
    const c = e.currentTarget;
    c.focus();
    const { x, y } = point(e), l = laterAt(x, y), h = !l && hitAt(x, y), end = !l && !h && endAt(x, y);
    const sel = keying().selected;
    if (l) {
      // The keys further on brought into view, from the start: as far as the furthest, with the room past it the ruler
      // leaves, no further than the sheet goes.
      const low = now.current.open?.low ?? 0;
      onView({ ...now.current.view, from: low, span: Math.min(most, Math.max(now.current.view.span, (l.last - low) * 1.05)) });
      return;
    }
    if (end) {
      drag.current = { kind: 'end', x0: x, end, length: end.run.length, moved: false };
    } else if (h) {
      const chosen = h.keys.every(k => isSelected(sel, k.ref, k.at));
      if (e.ctrlKey || e.metaKey) {
        selectSheet(selectKeys(sel, h.keys, chosen ? 'remove' : 'add'));
        return;
      }
      if (!chosen) selectSheet(selectKeys(sel, h.keys, e.shiftKey ? 'add' : 'only'));
      const hand = moveSelected(keying().selected, now.current.s);
      drag.current = { kind: 'keys', x0: x, t0: h.time, back: !!h.pass?.back, scale: e.shiftKey, playhead: headNow(), hand, others: null, begun: false, ending: false };
    } else {
      drag.current = { kind: 'box', x0: x, y0: y, x1: x, y1: y, how: e.shiftKey ? 'add' : e.ctrlKey || e.metaKey ? 'toggle' : 'only', moved: false, block: blockAt(x, y), bar: barAt(x, y), pointer: { clientX: e.clientX, clientY: e.clientY } };
    }
    c.setPointerCapture(e.pointerId);
  };
  const move = (e: ReactPointerEvent<HTMLCanvasElement>) => {
    const d = drag.current;
    if (!d) {
      const { x, y } = point(e), c = e.currentTarget, said = sayAt(x, y);
      c.style.cursor = laterAt(x, y) ? 'pointer' : !hitAt(x, y) && endAt(x, y) ? 'ew-resize' : hitAt(x, y) || blockAt(x, y) || barAt(x, y) ? 'pointer' : '';
      if (c.title !== said) c.title = said;
      return;
    }
    const { x, y } = point(e);
    if (d.kind === 'box') {
      d.pointer = { clientX: e.clientX, clientY: e.clientY };
      d.x1 = x;
      d.y1 = y;
      d.moved ||= Math.abs(x - d.x0) > DRAG || Math.abs(y - d.y0) > DRAG;
      scrollOn();
      repaint();
      return;
    }
    if (d.kind === 'end') {
      if (!d.moved && Math.abs(x - d.x0) <= DRAG) return;
      d.moved = true;
      const t = timeAtX(x) - d.end.pass.start;
      d.length = Math.max(0.01, e.ctrlKey ? t : Math.max(1 / frameRate(), snapFrame(t, false)));
      repaint();
      return;
    }
    if (d.ending || (!d.begun && Math.abs(x - d.x0) <= DRAG)) return;
    d.begun = true;
    const { view, rows, s } = now.current, low = view.from, high = view.from + view.span;
    d.others ??= otherKeys(s, rows.flatMap(r => (r.kind === 'track' || !r.open ? r.of : [])), d.hand.moving.parts, low, high);
    // The key taken lands on a frame, another key or the playhead, unless Ctrl is held; all of them stay in their runs.
    const { t, on: guide } = snapAt(timeAtX(x), view.width / view.span, d.others, e.ctrlKey || e.metaKey);
    if (d.scale) {
      const from = d.t0 - d.playhead;
      d.hand.to({ times: Math.abs(from) < 1e-6 ? 1 : Math.max(0, (t - d.playhead) / from), guide });
    } else d.hand.to({ by: (t - d.t0) * (d.back ? -1 : 1), guide });
  };
  // A box drawn to the top or the bottom, or past it, takes the rows along, while the pointer is there: the bottom may be
  // the display's own, which no pointer goes past.
  const scrolling = useRef(0);
  const scrollOn = () => {
    cancelAnimationFrame(scrolling.current);
    const step = () => {
      const d = drag.current, el = scroller.current, c = canvas.current;
      if (d?.kind !== 'box' || !d.moved || !el || !c) return;
      const r = c.getBoundingClientRect(), past = Math.max(0, d.pointer.clientY - (r.bottom - EDGE)) + Math.min(0, d.pointer.clientY - (r.top + EDGE / 2));
      if (!past) return;
      const was = el.scrollTop;
      el.scrollTop += Math.sign(past) * Math.min(ROW, Math.max(2, Math.abs(past) / 4));
      if (el.scrollTop === was) return;
      d.y1 = point(d.pointer).y;
      repaint();
      scrolling.current = requestAnimationFrame(step);
    };
    scrolling.current = requestAnimationFrame(step);
  };
  useEffect(() => () => cancelAnimationFrame(scrolling.current), []);
  // The keys in a box on the rows, whether those show or not: of a block too narrow to show its keys, none.
  const keysInside = (x0: number, x1: number, y0: number, y1: number) => {
    const { rows, s, open, view } = now.current, tracks = tracksByKey(s), out: { ref: TrackRef; at: number }[] = [], from = timeAtX(x0), to = timeAtX(x1);
    for (let r = Math.max(0, Math.floor(y0 / ROW)); r < rows.length && r * ROW <= y1; r++) {
      const mid = r * ROW + ROW / 2, row = rows[r];
      if (mid + 5 < y0 || mid - 5 > y1) continue;
      for (const ref of row.of) {
        const t = tracks.get(trackKey(ref)), along = t && lieOf(t, s, open);
        if (!t || !along || isInput(along)) continue;
        const ats = (t.motion.keys ?? []).map(k => +k.at);
        if (row.kind === 'track' && !along.main && !along.open && (along.length / view.span) * view.width < Math.max(KEYS_ROOM, ats.length * KEY_ROOM)) continue;
        const passes = passesIn(along, from, to);
        for (const at of ats) if (passes.some(p => timeOf(p, at) >= from && timeOf(p, at) <= to)) out.push({ ref, at });
      }
    }
    return out;
  };
  const up = async (e: ReactPointerEvent<HTMLCanvasElement>) => {
    const d = drag.current;
    if (!d) return;
    if (e.currentTarget.hasPointerCapture(e.pointerId)) e.currentTarget.releasePointerCapture(e.pointerId);
    if (d.kind === 'box') {
      drag.current = null;
      const sel = keying().selected;
      if (!d.moved) {
        // A bar pressed opens what moves the value, a block picks its track.
        if (d.bar && !d.block && d.how === 'only') {
          selectSheet(new Map(), [trackKey(d.bar.ref)]);
          // Once the press is over, which would else count as one beside the menu and close it.
          const at = { ref: d.bar.ref, x: e.clientX, y: e.clientY };
          setTimeout(() => setBound(at));
          repaint();
          return;
        }
        const b = d.block, key = b && trackKey(b.ref), was = keying().picked;
        if (d.how === 'only') selectSheet(new Map(), key ? [key] : []);
        else if (key) selectSheet(sel, was.includes(key) && d.how === 'toggle' ? was.filter(x => x !== key) : [...new Set([...was, key])]);
      } else {
        const x0 = Math.min(d.x0, d.x1), x1 = Math.max(d.x0, d.x1), y0 = Math.min(d.y0, d.y1), y1 = Math.max(d.y0, d.y1);
        selectSheet(selectKeys(sel, keysInside(x0 - 4, x1 + 4, y0, y1), d.how));
      }
      repaint();
      return;
    }
    if (d.kind === 'end') {
      drag.current = null;
      if (d.moved && Math.abs(d.length - d.end.run.length) > 1e-6) void edit(lengthSet(now.current.s, d.end.clip, +d.length.toFixed(4), !e.altKey));
      repaint();
      return;
    }
    drag.current = null;
    if (!d.begun) {
      // A key pressed and let go of where it was: it alone is selected, unless others were added to.
      const h = hitAt(d.x0, point(e).y);
      if (h && !e.shiftKey && keysOfSelection(keying().selected).reduce((n, k) => n + k.at.length, 0) > h.keys.length) selectSheet(selectKeys(new Map(), h.keys, 'only'));
      return;
    }
    await d.hand.end();
  };
  const cancel = () => {
    const d = drag.current;
    drag.current = null;
    if (d?.kind === 'keys') d.hand.cancel();
    repaint();
  };

  // A double click on a track where it has no key adds one there, as the track is at that moment; on a clip's block, it
  // opens the clip at that run.
  const double = (e: ReactMouseEvent<HTMLCanvasElement>) => {
    const { x, y } = point(e), block = blockAt(x, y);
    // The keys shown in a block open it too.
    if (block) return openClip(block.clip, block.n);
    if (hitAt(x, y)) return;
    const row = now.current.rows[Math.floor(y / ROW)];
    const t = row?.kind === 'track' && row.of.length ? tracksByKey(now.current.s).get(trackKey(row.of[0])) : undefined;
    if (!t) return;
    const along = lieOf(t, now.current.s, now.current.open);
    // A run of a clip is added to where the clip is open.
    if (isInput(along) || (along.clip && !along.open)) return;
    const time = snapFrame(timeAtX(x), e.ctrlKey || e.metaKey);
    const pass = passesIn(along, time, time).find(p => time >= p.start - 1e-6 && time <= p.end + 1e-6);
    if (!pass) return;
    const at = +(pass.back ? pass.end - time : time - pass.start).toFixed(4);
    const value = valueAlong(t, now.current.s, at);
    void edit([keySet(t.ref, { at, value, ...newEase(t, now.current.s, at) })]).then(a => {
      if (a.ok) selectSheet(selectKeys(new Map(), [{ ref: t.ref, at }], 'only'));
    });
  };

  const context = (e: ReactMouseEvent<HTMLCanvasElement>) => {
    e.preventDefault();
    const { x, y } = point(e), h = hitAt(x, y), sel = keying().selected;
    if (h && !h.keys.every(k => isSelected(sel, k.ref, k.at))) selectSheet(selectKeys(sel, h.keys, 'only'));
    // On a block or a row without keys there, its tracks are what the menu is of.
    const row = now.current.rows[Math.floor(y / ROW)], block = !h && blockAt(x, y);
    if (!h && row && (block || !sel.size)) rowTracks(row);
    setMenu({ x: e.clientX, y: e.clientY, row: row?.kind === 'track' ? row : null });
  };

  const wheel = (e: WheelEvent) => {
    const v = now.current.view;
    if (e.ctrlKey) {
      e.preventDefault();
      const r = canvas.current!.getBoundingClientRect();
      onView(zoomedAbout(v, Math.exp(-e.deltaY / 400), e.clientX - r.left - PAD, most));
    } else if (e.shiftKey && (e.deltaY || e.deltaX)) {
      e.preventDefault();
      const by = ((e.deltaY || e.deltaX) / Math.max(1, v.width)) * v.span;
      onView({ ...v, from: Math.max(0, Math.min(most, v.from + by)) });
    }
  };
  useEffect(() => {
    const el = scroller.current;
    el?.addEventListener('wheel', wheel, { passive: false });
    return () => el?.removeEventListener('wheel', wheel);
  });

  /* --- keys --- */
  const key = (e: ReactKeyboardEvent<HTMLElement>) => {
    const mod = e.ctrlKey || e.metaKey, sel = keying().selected, low = e.key.toLowerCase();
    if ((e.key === 'Delete' || e.key === 'Backspace') && sel.size) removeSelected();
    else if (mod && low === 'c') copySelected();
    else if (mod && low === 'v') pasteHere(selectedLayer()?.id ?? null);
    else if (mod && low === 'a') selectSheet(selectKeys(new Map(), keysOfRows(now.current.rows, now.current.s), 'only'));
    else if (e.key === 'Escape' && sel.size) selectSheet(new Map());
    else if (!mod && !e.altKey && low === 'k') keyTracks();
    else if ((e.key === 'ArrowLeft' || e.key === 'ArrowRight') && sel.size && !mod) {
      const by = (e.key === 'ArrowLeft' ? -1 : 1) * (e.shiftKey ? 10 : 1) * (now.current.open?.step ?? 1 / frameRate());
      void shiftSelected(sel, now.current.s, by);
    } else return;
    e.preventDefault();
    e.stopPropagation();
  };

  /* --- the names --- */
  const name = (row: SheetRow, e: ReactMouseEvent) => {
    const how = e.shiftKey ? 'add' : e.ctrlKey || e.metaKey ? 'toggle' : 'only';
    const picked = row.ref ? [trackKey(row.ref)] : [], was = keying().picked;
    selectSheet(selectKeys(keying().selected, keysOfRows([row], s), how), how === 'only' ? picked : [...new Set([...was, ...picked])]);
    // A layer's, an effect's or a bone's name selects it on the stage and in the panel too.
    followRow(row);
  };
  const height = rows.length * ROW;

  return (
    <>
      <TrackNames rows={rows} s={s} open={open} top={top} picked={new Set(k.picked)} naming={naming} onNaming={setNaming} onName={name} onMenu={(at, row) => setMenu({ ...at, row: row.kind === 'track' ? row : null })} />
      <div ref={area} className="time-keys" data-own-keys style={{ height: Math.max(height, size.h) }}>
        <canvas ref={canvas} tabIndex={0} aria-label={tr('timeline.keys')} style={{ height: size.h, top }}
          onPointerDown={down} onPointerMove={move} onPointerUp={up} onPointerCancel={cancel} onLostPointerCapture={() => { if (drag.current && drag.current.kind !== 'keys') cancel(); }}
          onDoubleClick={double} onContextMenu={context} onKeyDown={key} />
        {children}
      </div>
      <KeyMenu at={menu} onClose={() => setMenu(null)} onDelete={removeSelected} onRename={setNaming} />
      <TrackBinding of={bound} onClose={() => setBound(null)} />
    </>
  );
}

// The keys of every track these rows are of.
function keysOfRows(rows: SheetRow[], s: ProjectScene) {
  const tracks = tracksByKey(s), refs = new Map<string, TrackRef>();
  for (const row of rows) for (const ref of row.of) refs.set(trackKey(ref), ref);
  return [...refs].flatMap(([key, ref]) => (tracks.get(key)?.motion.keys ?? []).map(k => ({ ref, at: +k.at })));
}

function removeSelected() {
  const sel = keying().selected;
  if (!sel.size) return;
  void edit(keysOfSelection(sel).map(k => keyRemove(k, k.at)));
  selectSheet(new Map());
}

// Zoomed about x, as sheet.ts zoomed does, kept to what there is to show.
function zoomedAbout(v: View, by: number, x: number, most: number): View {
  const at = tOf(v, x), span = Math.min(most, Math.max(0.1, v.span / by));
  return { ...v, from: Math.min(Math.max(0, at - (x / Math.max(1, v.width)) * span), Math.max(0, most - span)), span };
}

// A track whose keys run along an input rather than time: a band across the row that says which; one in a clip, the
// clip's name with it, in its colour.
function drawInput(g: CanvasRenderingContext2D, i: Ink, said: string | undefined, input: string, colour: string, y: number, w: number, s: ProjectScene) {
  g.beginPath();
  g.roundRect(PAD, y + 3, Math.max(0, w - 2 * PAD), ROW - 7, 3);
  g.fillStyle = colour || '#4a8af4';
  g.globalAlpha = colour ? 0.3 : 0.16;
  g.fill();
  g.globalAlpha = 1;
  g.fillStyle = i.text;
  g.font = '11px Segoe UI, sans-serif';
  g.fillText(said ?? tr(input.startsWith('audio.') ? 'moves.by_sound' : 'moves.by_data', { what: inputName(input, s) }), PAD + 6, y + 16, w - 2 * PAD - 12);
}

// The bar of what moves a value without keys: light, with keys over it where the value has them too.
function drawBar(g: CanvasRenderingContext2D, i: Ink, x0: number, x1: number, y: number) {
  if (x1 - x0 < 2) return;
  g.beginPath();
  g.roundRect(x0 + 0.5, y + 3.5, x1 - x0 - 1, ROW - 8, 3);
  g.fillStyle = i.chosen;
  g.globalAlpha = 0.14;
  g.fill();
  g.globalAlpha = 0.55;
  g.strokeStyle = i.chosen;
  g.lineWidth = 1;
  g.stroke();
  g.globalAlpha = 1;
}
// What it says, in the widest place between the keys at `xs`, as much of it as there is room for.
function sayBar(g: CanvasRenderingContext2D, i: Ink, said: string, from: number, to: number, mid: number, xs: number[]) {
  let best: [number, number] = [from, from], at = from - 2;
  for (const x of [...xs.filter(x => x > from && x < to).sort((a, b) => a - b), to + 2]) {
    if (x - at > best[1] - best[0]) best = [at, x];
    at = x;
  }
  const room = best[1] - best[0] - 20;
  g.font = '11px Segoe UI, sans-serif';
  let text = said;
  while (text && g.measureText(text === said ? text : text + '…').width > room) text = text.slice(0, -1);
  if (text.length < Math.min(4, said.length)) return;
  const shown = text === said ? text : text.trimEnd() + '…';
  // The line from key to key is left out behind the words.
  if (xs.length) {
    const wide = g.measureText(shown).width + 8;
    g.fillStyle = i.under;
    g.fillRect(best[0] + 6, mid - 2, wide, 4);
    g.fillStyle = i.chosen;
    g.globalAlpha = 0.14;
    g.fillRect(best[0] + 6, mid - 2, wide, 4);
    g.globalAlpha = 1;
  }
  g.fillStyle = i.text;
  g.fillText(shown, best[0] + 10, mid + 4);
}

// A key's mark, by how the curve runs from it: a circle for an automatic ease, a square for a step, a rounded diamond for
// the other curves, a diamond for a straight line.
function drawKey(g: CanvasRenderingContext2D, x: number, y: number, ease: string, colour: string, chosen: boolean, r = 5) {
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

// The keys selected: how the curve runs from them, copied, pasted at the playhead, deleted.
function KeyMenu({ at, onClose, onDelete, onRename }: { at: { x: number; y: number; row: SheetRow | null } | null; onClose: () => void; onDelete: () => void; onRename: (key: string) => void }) {
  const target = useMemo(() => (at ? { getBoundingClientRect: () => new DOMRect(at.x, at.y, 0, 0) } : null), [at]);
  const sel = keying().selected, any = sel.size > 0;
  // The ease all the keys selected have, if they have one.
  const eases = new Set<string>();
  const s = at ? getState().project?.scene : null;
  if (s) for (const v of sel.values()) {
    const t = tracksByKey(s).get(trackKey(v.ref)), keys = t ? plainKeys(t, s) : [];
    for (const a of v.at) eases.add(keys.find(k => Math.abs(k.at - a) < 0.001)?.ease ?? 'linear');
  }
  const one = eases.size === 1 ? [...eases][0] : '';
  return (
    <Menu open={!!at} onOpenChange={(_, d) => { if (!d.open) onClose(); }} positioning={{ target, position: 'below', align: 'start', offset: 2 }}
      checkedValues={{ ease: one ? [one] : [] }} onCheckedValueChange={(_, d) => { if (any && d.checkedItems[0]) void edit([keysEase(keysOfSelection(keying().selected), d.checkedItems[0] as Ease)]); }}>
      <MenuPopover className="menu">
        <MenuList>
          {EASES.map(([ease, label]) => <MenuItemRadio key={ease} name="ease" value={ease} disabled={!any}>{tr(label)}</MenuItemRadio>)}
          <MenuDivider />
          <MenuItem secondaryContent="Ctrl+C" disabled={!any} onClick={() => copySelected()}>{tr('keys.copy')}</MenuItem>
          <MenuItem secondaryContent="Ctrl+V" disabled={!hasCopied()} onClick={() => pasteHere(selectedLayer()?.id ?? null)}>{tr('keys.paste')}</MenuItem>
          <MenuItem disabled={!any} onClick={() => { const s = scene(); if (s) void alignSelected(keying().selected, s); }}>{tr('keys.align_head')}</MenuItem>
          <MenuItem secondaryContent="Delete" disabled={!any} onClick={onDelete}>{tr('keys.delete')}</MenuItem>
          <TrackItems row={at?.row ?? null} onRename={onRename} before={<MenuDivider />} />
          <ClipItems />
        </MenuList>
      </MenuPopover>
    </Menu>
  );
}

