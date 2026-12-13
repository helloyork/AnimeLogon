// Arranging the themes of the library: a card dragged with the mouse follows the pointer, the others make room
// for it, and where it is let go is its place; Esc puts it back. Alt and an arrow key move the card that has the
// focus. A finger scrolls the page, as anywhere. Favourites stay before the others: a card goes no further
// than its own group. One marked or unmarked while the page was open, which left its card where it was, comes to
// its group as soon as a card is moved.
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

// `regroup` brings the groups up to date with the favourites as they are.
export function useArranging(groups: string[][], regroup: () => void) {
  const ids = groups.flat();
  // As last drawn, for what goes on over several drawings.
  const now = useRef(groups);
  now.current = groups;
  const grid = useRef<HTMLDivElement>(null);
  const [drag, setDrag] = useState<{ id: string; from: number; to: number } | null>(null);
  const boxes = useRef<Box[]>([]);  // the cards' places when the drag began, on the page as it scrolls
  const clickless = useRef(false);

  // Themes that came or went, or changed places, while one was held: it is let go of.
  const abandon = useRef<(() => void) | null>(null);
  const heldIn = useRef('');  // the themes as they were listed when the one held was taken up
  const listed = ids.join(',');
  useEffect(() => { if (heldIn.current && heldIn.current !== listed) abandon.current?.(); }, [listed]);
  useEffect(() => () => abandon.current?.(), []);

  const cards = () => [...grid.current!.querySelectorAll<HTMLElement>(':scope > [data-theme]')];
  // The place of a theme, -1 for one that is gone, and those of its group.
  const placeOf = (id: string) => {
    const all = now.current.flat(), group = now.current.find(g => g.includes(id)) ?? [id], first = all.indexOf(group[0]);
    return { group, from: all.indexOf(id), first, last: first + group.length - 1 };
  };
  const place = (id: string, to: number) => {
    const { group, from, first } = placeOf(id);
    if (to !== from) arrangeThemes(moved(group, from - first, to - first));
  };
  // Every card where it is, then the groups as they should be.
  const gather = () => {
    const was = new Map(cards().map(el => [el, el.getBoundingClientRect()]));
    flushSync(regroup);
    return was;
  };

  function grab(e: ReactPointerEvent<HTMLElement>, id: string) {
    const card = e.currentTarget.closest<HTMLElement>('[data-theme]'), scroller = e.currentTarget.closest<HTMLElement>('.scroll');
    if (e.button !== 0 || e.pointerType === 'touch' || !card || !scroller) return;
    const x0 = e.clientX, y0 = e.clientY, scroll0 = scroller.scrollTop;
    const on = (r: DOMRect): Box => ({ left: r.left, top: r.top + scroller.scrollTop, width: r.width, height: r.height });
    let moving = false, x = x0, y = y0, from = 0, first = 0, last = 0, to = 0, frame = 0;
    let taken: Box = { left: 0, top: 0, width: 0, height: 0 };  // where the card was when it was taken up
    const update = () => {
      const left = taken.left + x - x0, top = taken.top + y - y0 + scroller.scrollTop - scroll0, own = boxes.current[from];
      card.style.transform = `translate(${left - own.left}px, ${top - own.top}px)`;
      const next = placeAt(boxes.current, first, last, left + taken.width / 2, top + taken.height / 2);
      if (next !== to) setDrag({ id, from, to: to = next });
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
        if (placeOf(id).from < 0) return leave();  // gone since it was pressed
        moving = true;
        taken = on(card.getBoundingClientRect());
        const was = gather();
        ({ from, first, last } = placeOf(id));
        to = from;
        boxes.current = cards().map(el => on(el.getBoundingClientRect()));
        heldIn.current = now.current.flat().join(',');
        setDrag({ id, from, to });
        was.forEach((r, el) => { if (el !== card) glide(el, r); });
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
      heldIn.current = '';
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
        place(id, at);
      });
      card.style.transform = '';
      glide(card, was, true);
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
    const card = e.currentTarget.closest<HTMLElement>('[data-theme]'), was = gather(), { from, first, last } = placeOf(id);
    flushSync(() => place(id, placeBy(e.key, cards().map(el => el.getBoundingClientRect()), first, last, from)));
    was.forEach((r, el) => glide(el, r, el === card));
    card?.scrollIntoView({ block: 'nearest' });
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

// A card comes to its place from where it was, `over` the others or among them.
function glide(el: HTMLElement, was: DOMRect, over = false) {
  if (calm() || !el.isConnected) return;
  const now = el.getBoundingClientRect(), dx = was.left - now.left, dy = was.top - now.top;
  if (Math.hypot(dx, dy) < 1) return;
  // To wherever it is drawn by then: the others are already making room for the one held.
  el.animate({ transform: [`translate(${dx}px, ${dy}px)`], ...(over ? { zIndex: [1, 1] } : {}) }, { duration: 167, easing: ARRIVE });
}
