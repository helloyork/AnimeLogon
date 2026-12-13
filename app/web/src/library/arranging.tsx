// Arranging the themes of the library: a card dragged with the mouse follows the pointer, the others make room
// for it, and where it is let go is its place; Esc puts it back. Alt and an arrow key move the card that has the
// focus. A finger scrolls the page, as anywhere. Favourites stay before the others: a card goes no further
// than its own group.
import { useEffect, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { flushSync } from 'react-dom';
import { ARRIVE, calm } from '../motion';
import { arrangeThemes } from '../store';
import { moved, placeAfter, placeAt, placeBy, type Box } from './arrange';

// How far the pointer goes before a press is a drag, not a click.
const SLACK = 5;
// How near the top or the bottom of the page a card held there scrolls it.
const EDGE = 48;

export type Arranging = ReturnType<typeof useArranging>;

export function useArranging(groups: string[][]) {
  const ids = groups.flat();
  const grid = useRef<HTMLDivElement>(null);
  const [drag, setDrag] = useState<{ id: string; from: number; to: number } | null>(null);
  const boxes = useRef<Box[]>([]);  // the cards' places when the drag began, on the page as it scrolls
  const clickless = useRef(false);

  // Themes that came or went, or changed places, while one was held: it is let go of.
  const abandon = useRef<(() => void) | null>(null);
  const listed = ids.join(',');
  useEffect(() => () => abandon.current?.(), [listed]);

  const cards = () => [...grid.current!.querySelectorAll<HTMLElement>(':scope > [data-theme]')];
  const rangeOf = (id: string) => {
    const group = groups.find(g => g.includes(id)) ?? [id], first = ids.indexOf(group[0]);
    return { group, first, last: first + group.length - 1 };
  };
  const place = (id: string, from: number, to: number) => {
    const { group, first } = rangeOf(id);
    if (to !== from) arrangeThemes(moved(group, from - first, to - first));
  };

  function grab(e: ReactPointerEvent<HTMLElement>, id: string) {
    const card = e.currentTarget.closest<HTMLElement>('[data-theme]'), scroller = e.currentTarget.closest<HTMLElement>('.scroll');
    const from = ids.indexOf(id), { group, first, last } = rangeOf(id);
    if (e.button !== 0 || e.pointerType === 'touch' || !card || !scroller || from < 0 || group.length < 2) return;
    const x0 = e.clientX, y0 = e.clientY, scroll0 = scroller.scrollTop;
    let moving = false, x = x0, y = y0, to = from, frame = 0;
    const update = () => {
      const dx = x - x0, dy = y - y0 + scroller.scrollTop - scroll0, b = boxes.current[from];
      card.style.transform = `translate(${dx}px, ${dy}px)`;
      const now = placeAt(boxes.current, first, last, b.left + b.width / 2 + dx, b.top + b.height / 2 + dy);
      if (now !== to) setDrag({ id, from, to: to = now });
    };
    const scroll = () => {
      const r = scroller.getBoundingClientRect();
      const by = y < r.top + EDGE ? (y - r.top - EDGE) / 3 : y > r.bottom - EDGE ? (y - r.bottom + EDGE) / 3 : 0;
      if (by) {
        scroller.scrollTop += by;
        update();
      }
      frame = requestAnimationFrame(scroll);
    };
    const move = (ev: PointerEvent) => {
      x = ev.clientX;
      y = ev.clientY;
      if (!moving) {
        if (Math.hypot(x - x0, y - y0) < SLACK) return;
        moving = true;
        boxes.current = cards().map(el => {
          const r = el.getBoundingClientRect();
          return { left: r.left, top: r.top + scroller.scrollTop, width: r.width, height: r.height };
        });
        setDrag({ id, from, to });
        frame = requestAnimationFrame(scroll);
      }
      update();
    };
    const leave = () => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', drop);
      window.removeEventListener('pointercancel', cancel);
      window.removeEventListener('resize', cancel);
      window.removeEventListener('keydown', escape, true);
      cancelAnimationFrame(frame);
      abandon.current = null;
    };
    // To `at`, from where it is held.
    const settle = (at: number) => {
      leave();
      if (!moving) return;
      // The click that follows the release does not put the theme in use.
      clickless.current = true;
      window.setTimeout(() => { clickless.current = false; }, 0);
      const was = card.getBoundingClientRect();
      flushSync(() => {
        setDrag(null);
        place(id, from, at);
      });
      card.style.transform = '';
      glide(card, was);
    };
    const drop = () => settle(to);
    const cancel = () => settle(from);
    const escape = (ev: KeyboardEvent) => {
      if (ev.key !== 'Escape' || !moving) return;
      ev.preventDefault();
      ev.stopPropagation();
      cancel();
    };
    abandon.current?.();
    abandon.current = () => {
      leave();
      card.style.transform = '';
      setDrag(null);
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', drop);
    window.addEventListener('pointercancel', cancel);
    window.addEventListener('resize', cancel);
    window.addEventListener('keydown', escape, true);
  }

  function key(e: ReactKeyboardEvent<HTMLElement>, id: string) {
    if (!e.altKey || e.ctrlKey || e.shiftKey || !e.key.startsWith('Arrow')) return;
    // Alt+Left goes back everywhere else (App.tsx).
    e.preventDefault();
    e.stopPropagation();
    if (drag) return;
    const all = cards(), was = all.map(el => el.getBoundingClientRect());
    const from = ids.indexOf(id), { first, last } = rangeOf(id), to = placeBy(e.key, was, first, last, from);
    if (to === from) return;
    flushSync(() => place(id, from, to));
    all.forEach((el, i) => glide(el, was[i]));
    all[from].scrollIntoView({ block: 'nearest' });
  }

  // How the card of theme `id` is drawn while one is held: that one as the pointer has it, the others in the
  // places they would have.
  function shift(id: string): { lifted?: boolean; transform?: string } {
    if (!drag) return {};
    if (id === drag.id) return { lifted: true };
    const at = ids.indexOf(id), a = boxes.current[at], b = boxes.current[placeAfter(at, drag.from, drag.to)];
    return a && b && a !== b ? { transform: `translate(${b.left - a.left}px, ${b.top - a.top}px)` } : {};
  }

  return { grid, grab, key, shift, arranging: !!drag, clicked: () => !clickless.current };
}

// A card comes to its place from where it was.
function glide(el: HTMLElement, was: DOMRect) {
  if (calm() || !el.isConnected) return;
  const now = el.getBoundingClientRect(), dx = was.left - now.left, dy = was.top - now.top;
  if (Math.hypot(dx, dy) < 1) return;
  el.animate([{ transform: `translate(${dx}px, ${dy}px)`, zIndex: 1 }, { transform: 'none', zIndex: 1 }], { duration: 167, easing: ARRIVE });
}
