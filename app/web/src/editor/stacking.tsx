// The order the open theme's components are drawn in, which a later one covers an earlier one by
// (store.ts restack): the four commands that change it, as menu items and as a menu at the pointer,
// and the list of components, top first, whose rows are dragged by their grips to another place.
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { Menu, MenuItem, MenuList, MenuPopover } from '@fluentui/react-components';
import { t as tr } from '../i18n';
import { calm } from '../motion';
import { restack, restacked, setOrder, useStore, type Restack } from '../store';

const COMMANDS: [Restack, 'inspector.order.front' | 'inspector.order.forward' | 'inspector.order.backward' | 'inspector.order.back', string][] = [
  ['front', 'inspector.order.front', 'Ctrl+Shift+]'],
  ['forward', 'inspector.order.forward', 'Ctrl+]'],
  ['backward', 'inspector.order.backward', 'Ctrl+['],
  ['back', 'inspector.order.back', 'Ctrl+Shift+['],
];

// The keys the stage's page takes for them (EditorPage.tsx): ] forward, [ backward, with Shift to the end.
export function restackFor(e: KeyboardEvent): Restack | null {
  if (!(e.ctrlKey || e.metaKey) || e.altKey) return null;
  if (e.code === 'BracketRight') return e.shiftKey ? 'front' : 'forward';
  if (e.code === 'BracketLeft') return e.shiftKey ? 'back' : 'backward';
  return null;
}

// Each command, unavailable where it would leave the component where it is.
export function OrderItems({ id }: { id: string }) {
  useStore();
  return (
    <>
      {COMMANDS.map(([how, label, keys]) => (
        <MenuItem key={how} disabled={!restacked(id, how)} secondaryContent={keys} onClick={() => restack(id, how)}>{tr(label)}</MenuItem>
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

// The list of components, top first (`ids`, the theme's instances from the bottom up, reversed).
// A row is dragged by its grip: it follows the pointer, the rows it passes make room, and where it
// is let go is its place; the arrow keys on a grip move it up or down one row. The new order shows
// at once and holds until the native side's state says it.
export function useReorder(bottomUp: string[]) {
  const shownFromState = useMemo(() => [...bottomUp].reverse(), [bottomUp.join(',')]);
  const [pending, setPending] = useState<string[] | null>(null);
  // The order the state says replaces the one shown until it came.
  useEffect(() => setPending(null), [bottomUp.join(',')]);
  useEffect(() => {
    if (!pending) return;
    const timer = window.setTimeout(() => setPending(null), 3000);
    return () => clearTimeout(timer);
  }, [pending]);
  const rows = pending ?? shownFromState;

  const list = useRef<HTMLDivElement>(null);
  const [drag, setDrag] = useState<{ id: string; from: number; to: number; dy: number; height: number } | null>(null);
  const dragRef = useRef(drag);
  dragRef.current = drag;

  const place = (top: string[]) => {
    if (top.join(',') === rows.join(',')) return;
    setPending(top);
    setOrder([...top].reverse());
  };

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
    const els = [...list.current.querySelectorAll<HTMLElement>('[data-row]')];
    const rects = els.map(el => el.getBoundingClientRect());
    const scroller = list.current.closest<HTMLElement>('.inspector') ?? (document.scrollingElement as HTMLElement);
    const y0 = e.clientY, scroll0 = scroller.scrollTop, height = rects[from].height;
    let moved = false, lastY = y0, frame = 0;
    const update = () => {
      const dy = lastY - y0 + (scroller.scrollTop - scroll0);
      const middle = rects[from].top + rects[from].height / 2 + dy;
      let to = 0;
      rects.forEach((r, j) => { if (j !== from && r.top + r.height / 2 < middle) to++; });
      setDrag({ id, from, to, dy, height });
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
      if (!moved && Math.abs(lastY - y0) < 3) return;
      if (!moved) frame = requestAnimationFrame(edge);
      moved = true;
      update();
    };
    const up = (ev: PointerEvent) => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      window.removeEventListener('pointercancel', up);
      cancelAnimationFrame(frame);
      const d = dragRef.current;
      setDrag(null);
      if (!moved || !d || ev.type === 'pointercancel') return;
      // The click that follows the release is no click on the grip.
      dragged.current = true;
      window.setTimeout(() => { dragged.current = false; }, 0);
      settling.current = { id, from: rects[from].top + d.dy - (scroller.scrollTop - scroll0) };
      const top = rows.filter(x => x !== id);
      top.splice(d.to, 0, id);
      place(top);
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', up);
    window.addEventListener('pointercancel', up);
  }

  // A click on a grip opens its component, as a click on its row does, unless it ended a drag.
  const dragged = useRef(false);
  const clicked = () => !dragged.current;

  // Up and down one row from the keyboard, the grip keeping the focus.
  function key(e: ReactKeyboardEvent<HTMLElement>, id: string) {
    const at = rows.indexOf(id), to = e.key === 'ArrowUp' ? at - 1 : e.key === 'ArrowDown' ? at + 1 : -1;
    if (e.key !== 'ArrowUp' && e.key !== 'ArrowDown') return;
    e.preventDefault();
    e.stopPropagation();
    if (to < 0 || to >= rows.length) return;
    const top = rows.filter(x => x !== id);
    top.splice(to, 0, id);
    place(top);
  }

  // How a row is drawn while one is dragged: the one dragged under the pointer, those it has
  // passed moved aside by its height.
  function shift(id: string): { transform?: string; lifted?: boolean } {
    const d = drag;
    if (!d) return {};
    if (id === d.id) return { transform: `translateY(${d.dy}px)`, lifted: true };
    const j = rows.indexOf(id);
    if (d.to > d.from && j > d.from && j <= d.to) return { transform: `translateY(${-d.height}px)` };
    if (d.to < d.from && j >= d.to && j < d.from) return { transform: `translateY(${d.height}px)` };
    return {};
  }

  return { rows, list, grab, key, shift, clicked, dragging: !!drag };
}
