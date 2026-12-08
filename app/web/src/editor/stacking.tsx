// The order the open theme's components and layers are drawn in, in which a later one covers an earlier one
// (store.ts moveTo): the four commands that change it, as menu items and as a menu at the pointer, and the
// list of them, top first, whose rows are dragged by their grips to another place (Outline.tsx).
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type CSSProperties, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { Menu, MenuItem, MenuList, MenuPopover } from '@fluentui/react-components';
import { t as tr } from '../i18n';
import { calm } from '../motion';
import { moveTo, placeFor, restack, setState, useStore, type Restack } from '../store';
import type { StackItem } from '../types';
import { placeOf, rowAt, target } from './stackrows';

const COMMANDS: [Restack, 'inspector.order.front' | 'inspector.order.forward' | 'inspector.order.backward' | 'inspector.order.back', string][] = [
  ['front', 'inspector.order.front', 'Ctrl+Shift+]'],
  ['forward', 'inspector.order.forward', 'Ctrl+]'],
  ['backward', 'inspector.order.backward', 'Ctrl+['],
  ['back', 'inspector.order.back', 'Ctrl+Shift+['],
];

// The keys the stage's page takes for them (keys.ts): ] forward, [ backward, with Shift to the end.
export function restackFor(e: KeyboardEvent): Restack | null {
  if (!(e.ctrlKey || e.metaKey) || e.altKey) return null;
  if (e.code === 'BracketRight') return e.shiftKey ? 'front' : 'forward';
  if (e.code === 'BracketLeft') return e.shiftKey ? 'back' : 'backward';
  return null;
}

// Each command, unavailable where it would leave the item where it is.
export function OrderItems({ id }: { id: string }) {
  useStore();
  return (
    <>
      {COMMANDS.map(([how, label, keys]) => (
        <MenuItem key={how} disabled={placeFor(id, how) === null} secondaryContent={keys} onClick={() => restack(id, how)}>{tr(label)}</MenuItem>
      ))}
    </>
  );
}

// The commands in a menu where the pointer was pressed with its right button.
export interface MenuAt {
  x: number;
  y: number;
  id: string;
}
export function OrderMenu({ at, onClose }: { at: MenuAt | null; onClose: () => void }) {
  const target = useMemo(() => (at ? { getBoundingClientRect: () => new DOMRect(at.x, at.y, 0, 0) } : null), [at]);
  return (
    <Menu open={!!at} onOpenChange={(_, d) => { if (!d.open) onClose(); }} positioning={{ target, position: 'below', align: 'start', offset: 2 }}>
      <MenuPopover className="menu">
        <MenuList>{at && <OrderItems id={at.id} />}</MenuList>
      </MenuPopover>
    </Menu>
  );
}

// A layer held at the next one: which, where to say so, and the line it is held at.
interface Stop {
  layer: string;
  at: CSSProperties;
  line: CSSProperties | null;
}
interface Dragged {
  id: string;
  from: number;
  to: number;
  dy: number;
  pitch: number;  // how far the rows it passes make way
  stop: Stop | null;
}
export type Reorder = ReturnType<typeof useReorder>;

// How long a layer that was moved by its keys says what held it.
const STOP_MS = 2500;
// How far a layer held back still follows the pointer.
const GIVE = 6;

// The list of the stack's items, top first. A row is dragged by its grip: it follows the pointer, the rows
// it passes make room, and where it is let go is its place; the arrow keys on a grip move it up or down one
// row. It goes no further than the item may (stackrows.ts). The new order shows at once and holds until the
// native side has made the move.
export function useReorder(stack: StackItem[]) {
  const { moved } = useStore();
  const items = useMemo(() => new Map(stack.map(i => [i.id, i])), [stack]);
  const [pending, setPending] = useState<{ rows: string[]; seq: number } | null>(null);
  useEffect(() => {
    if (!pending) return;
    if (moved >= pending.seq) return setPending(null);
    const timer = window.setTimeout(() => setPending(null), 3000);
    return () => clearTimeout(timer);
  }, [pending, moved]);
  const waiting = pending && moved < pending.seq && pending.rows.length === stack.length && pending.rows.every(id => items.has(id));
  const rows = waiting ? pending.rows : stack.map(i => i.id).reverse();

  const list = useRef<HTMLDivElement>(null);
  const [drag, setDrag] = useState<Dragged | null>(null);
  const dragRef = useRef(drag);
  dragRef.current = drag;

  // Beside the list, where the stage is: the panel may be at either side of it.
  const tipAt = (y: number): CSSProperties => {
    const r = list.current!.getBoundingClientRect();
    return r.left > window.innerWidth / 2 ? { top: y, right: window.innerWidth - r.left + 12 } : { top: y, left: r.right + 12 };
  };
  // What held a layer moved by its keys.
  const [held, setHeld] = useState<Stop | null>(null);
  useEffect(() => {
    if (!held) return;
    const timer = window.setTimeout(() => setHeld(null), STOP_MS);
    return () => clearTimeout(timer);
  }, [held]);

  const place = (id: string, row: number) => {
    const top = rows.filter(x => x !== id);
    top.splice(row, 0, id);
    if (top.join(',') !== rows.join(',')) setPending({ rows: top, seq: moveTo(id, placeOf(row, rows.length)) });
  };
  const shown = () => rows.map(id => items.get(id)!);

  // A row settling into its place from where it was let go.
  const settling = useRef<{ id: string; from: number } | null>(null);
  useLayoutEffect(() => {
    const s = settling.current;
    settling.current = null;
    const el = s && list.current?.querySelector<HTMLElement>(`[data-row="${CSS.escape(s.id)}"]`);
    if (!el || calm()) return;
    const delta = s.from - el.getBoundingClientRect().top;
    if (Math.abs(delta) > 0.5) el.animate([{ transform: `translateY(${delta}px)` }, { transform: 'none' }], { duration: 167, easing: 'cubic-bezier(0, 0, 0, 1)' });
  });

  function grab(e: ReactPointerEvent<HTMLElement>, id: string) {
    if (e.button !== 0 || !list.current) return;
    const from = rows.indexOf(id);
    if (from < 0) return;
    e.preventDefault();
    setHeld(null);
    const all = shown(), layer = all[from].kind === 'layer';
    const rects = [...list.current.querySelectorAll<HTMLElement>('[data-row]')].map(el => el.getBoundingClientRect());
    const gap = parseFloat(getComputedStyle(list.current).rowGap) || 0;
    const scroller = list.current.closest<HTMLElement>('[data-scrolls]') ?? (document.scrollingElement as HTMLElement);
    const y0 = e.clientY, scroll0 = scroller.scrollTop, pitch = rects[from].height + gap;
    // A layer goes no further than the rows it may have, and a little.
    const highest = target(all, from, 0).row, lowest = target(all, from, all.length - 1).row;
    const up = rects[highest].top - rects[from].top - GIVE, down = rects[lowest].bottom - rects[from].bottom + GIVE;
    let moving = false, lastY = y0, frame = 0;
    const update = () => {
      const scrolled = scroller.scrollTop - scroll0, asked = lastY - y0 + scrolled;
      const { row: to, stop } = target(all, from, rowAt(rects, from, rects[from].top + rects[from].height / 2 + asked));
      // The edge it is held at: of the row it has come to, on the side of the layer that holds it.
      const above = asked < 0, edge = above ? rects[highest].top - gap / 2 : rects[lowest].bottom + gap / 2, box = list.current!.getBoundingClientRect();
      setDrag({
        id, from, to, pitch, dy: layer ? Math.min(down, Math.max(up, asked)) : asked,
        stop: !stop ? null : {
          layer: stop, at: tipAt(lastY - 14),
          line: { top: edge - scrolled - 1, left: box.left, width: box.width },
        },
      });
    };
    // Near the top or bottom of the panel it scrolls, for a list longer than the panel.
    const edge = () => {
      const r = scroller.getBoundingClientRect(), zone = 32;
      const v = lastY < r.top + zone ? -(r.top + zone - lastY) / 2 : lastY > r.bottom - zone ? (lastY - r.bottom + zone) / 2 : 0;
      if (v) {
        scroller.scrollTop += v;
        update();
      }
      frame = requestAnimationFrame(edge);
    };
    const move = (ev: PointerEvent) => {
      lastY = ev.clientY;
      if (!moving && Math.abs(lastY - y0) < 3) return;
      if (!moving) frame = requestAnimationFrame(edge);
      moving = true;
      update();
    };
    const end = (ev: PointerEvent) => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', end);
      window.removeEventListener('pointercancel', end);
      cancelAnimationFrame(frame);
      const d = dragRef.current;
      setDrag(null);
      // What was pointed at meanwhile was left alone; the row under the pointer says so again as it moves.
      if (moving) setState({ hover: null });
      if (!moving || !d || ev.type === 'pointercancel') return;
      // The click that follows the release is no click on the grip.
      dragged.current = true;
      window.setTimeout(() => { dragged.current = false; }, 0);
      settling.current = { id, from: rects[from].top + d.dy - (scroller.scrollTop - scroll0) };
      place(id, d.to);
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', end);
    window.addEventListener('pointercancel', end);
  }

  // A click on a grip opens its item, as a click on its row does, unless it ended a drag.
  const dragged = useRef(false);
  const clicked = () => !dragged.current;

  // Up and down one row from the keyboard, the grip keeping the focus.
  function key(e: ReactKeyboardEvent<HTMLElement>, id: string) {
    const step = e.key === 'ArrowUp' ? -1 : e.key === 'ArrowDown' ? 1 : 0;
    if (!step || e.ctrlKey || e.altKey) return;
    e.preventDefault();
    e.stopPropagation();
    const at = rows.indexOf(id);
    if (at < 0) return;
    const { row, stop } = target(shown(), at, at + step);
    if (stop) setHeld({ layer: stop, at: tipAt(e.currentTarget.getBoundingClientRect().top), line: null });
    place(id, row);
  }

  // How a row is drawn while one is dragged: the one dragged under the pointer, those it has
  // passed moved aside by its height.
  function shift(id: string): { transform?: string; lifted?: boolean } {
    const d = drag;
    if (!d) return {};
    if (id === d.id) return { transform: `translateY(${d.dy}px)`, lifted: true };
    const j = rows.indexOf(id);
    if (d.to > d.from && j > d.from && j <= d.to) return { transform: `translateY(${-d.pitch}px)` };
    if (d.to < d.from && j >= d.to && j < d.from) return { transform: `translateY(${d.pitch}px)` };
    return {};
  }

  return { rows, list, grab, key, shift, clicked, dragging: !!drag, stop: drag?.stop ?? held };
}
