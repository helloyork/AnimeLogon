// Arranging the themes of the library: a card dragged with the mouse follows the pointer, the others make room
// for it, and where it is let go is its place; Esc puts it back. Alt and an arrow key move the card that has the
// focus. A finger scrolls the page, as anywhere. Favourites stay before the others: a card goes no further
// than its own group. Whatever changes a card's place, it comes there from where it was seen.
import { useEffect, useLayoutEffect, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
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
  // As last drawn, for what goes on over several drawings.
  const now = useRef(groups);
  now.current = groups;
  const grid = useRef<HTMLDivElement>(null);
  const [drag, setDrag] = useState<{ id: string; from: number; to: number } | null>(null);
  const boxes = useRef<Box[]>([]);  // the cards' places when the drag began, on the page as it scrolls
  const clickless = useRef(false);

  // Themes that came or went, or changed places, while one was held: it is let go of.
  const abandon = useRef<(() => void) | null>(null);
  const held = useRef<HTMLElement | null>(null);
  const heldIn = useRef('');  // the themes as they were listed when the one held was taken up
  const listed = ids.join(',');
  useEffect(() => { if (heldIn.current && heldIn.current !== listed) abandon.current?.(); }, [listed]);
  useEffect(() => () => abandon.current?.(), []);

  const cards = () => [...grid.current!.querySelectorAll<HTMLElement>(':scope > [data-theme]')];

  // Where every card is seen, taken just before the document changes: while the cards are drawn for other places, or
  // earlier by who moves one. Then each comes to its place from there, but for the one held, which has the pointer's.
  // The one moved goes over the others; with none, as when a theme is marked a favourite, the one that goes furthest.
  const seen = useRef<Map<HTMLElement, DOMRect> | null>(null);
  const look = () => { seen.current = new Map(cards().map(el => [el, el.getBoundingClientRect()])); };
  const places = drag ? `${listed} ${drag.id} ${drag.to}` : listed, drawn = useRef(places);
  if (drawn.current !== places && grid.current && !seen.current) look();
  useLayoutEffect(() => {
    drawn.current = places;
    const ways = [...seen.current ?? []].filter(([el]) => el.isConnected && !(drag && el === held.current)).map(([el, was]) => {
      const is = el.getBoundingClientRect(), dx = was.left - is.left, dy = was.top - is.top;
      return { el, dx, dy, far: Math.hypot(dx, dy) };
    });
    const over = held.current ?? ways.reduce<(typeof ways)[number] | null>((a, b) => (a && a.far >= b.far ? a : b), null)?.el;
    if (!calm()) for (const { el, dx, dy, far } of ways) if (far >= 1) glide(el, dx, dy, el === over);
    seen.current = null;
    if (!drag) held.current = null;
  }, [places]);
  // Done now, with what was seen for it and who was moved: when nothing changed places, neither is for what comes next.
  const change = (f: () => void) => {
    flushSync(f);
    seen.current = null;
    if (!abandon.current) held.current = null;
  };

  // The place of a theme, -1 for one that is gone, and those of its group.
  const placeOf = (id: string) => {
    const all = now.current.flat(), group = now.current.find(g => g.includes(id)) ?? [id], first = all.indexOf(group[0]);
    return { group, from: all.indexOf(id), first, last: first + group.length - 1 };
  };
  const place = (id: string, to: number) => {
    const { group, from, first } = placeOf(id);
    if (to !== from) arrangeThemes(moved(group, from - first, to - first));
  };

  function grab(e: ReactPointerEvent<HTMLElement>, id: string) {
    const card = e.currentTarget.closest<HTMLElement>('[data-theme]'), scroller = e.currentTarget.closest<HTMLElement>('.scroll');
    if (e.button !== 0 || e.pointerType === 'touch' || !card || !scroller) return;
    const x0 = e.clientX, y0 = e.clientY, scroll0 = scroller.scrollTop;
    const seenAt = (el: HTMLElement): Box => {
      const r = el.getBoundingClientRect();
      return { left: r.left, top: r.top + scroller.scrollTop, width: r.width, height: r.height };
    };
    let moving = false, x = x0, y = y0, from = 0, first = 0, last = 0, to = 0, frame = 0;
    let taken: Box = { left: 0, top: 0, width: 0, height: 0 }, own = taken;  // where the card was when it was taken up, and its place
    // It is put in place `to` among the others, and drawn where the pointer has it.
    const hold = () => {
      flushSync(() => setDrag({ id, from, to }));
      own = atRest(card, seenAt(card));
    };
    const update = () => {
      const left = taken.left + x - x0, top = taken.top + y - y0 + scroller.scrollTop - scroll0;
      const next = placeAt(boxes.current, first, last, left + taken.width / 2, top + taken.height / 2);
      if (next !== to) {
        to = next;
        hold();
      }
      card.style.transform = `translate(${left - own.left}px, ${top - own.top}px)`;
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
        taken = seenAt(card);
        for (const a of card.getAnimations()) if (a.id === GLIDE) a.cancel();
        ({ from, first, last } = placeOf(id));
        to = from;
        boxes.current = cards().map(el => atRest(el, seenAt(el)));
        held.current = card;
        heldIn.current = now.current.flat().join(',');
        hold();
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
      look();
      card.style.transform = '';
      change(() => {
        setDrag(null);
        place(id, at);
      });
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
      if (moving && grid.current) look();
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
    const card = e.currentTarget.closest<HTMLElement>('[data-theme]'), { from, first, last } = placeOf(id);
    held.current = card;
    const boxes = cards().map(el => atRest(el, el.getBoundingClientRect()));
    change(() => place(id, placeBy(e.key, boxes, first, last, from)));
    card?.scrollIntoView({ block: 'nearest' });
  }

  // How the card of theme `id` is drawn while one is held: each in the place it has if that one is let go of, so
  // that letting go changes nothing on the page.
  const shift = (id: string): { lifted?: boolean; order?: number } =>
    (drag ? { lifted: id === drag.id, order: placeAfter(ids.indexOf(id), drag.from, drag.to) } : {});

  return { grid, grab, key, shift, arranging: !!drag, clicked: () => !clickless.current };
}

// Where a card seen at `box` is once it has come to its place.
function atRest(el: HTMLElement, box: Box): Box {
  const off = new DOMMatrixReadOnly(getComputedStyle(el).transform);
  return { left: box.left - off.e, top: box.top - off.f, width: box.width, height: box.height };
}

const GLIDE = 'place';
// A card comes to its place from (dx, dy) away, `over` the others or among them. What is left of the way is added to
// wherever it is drawn, so one sent elsewhere on its way there goes on from where it is.
function glide(el: HTMLElement, dx: number, dy: number, over: boolean) {
  el.animate({ transform: [`translate(${dx}px, ${dy}px)`, 'translate(0, 0)'], ...(over ? { zIndex: [1, 1] } : {}) },
    { id: GLIDE, duration: 167, easing: ARRIVE, composite: 'add' });
}
