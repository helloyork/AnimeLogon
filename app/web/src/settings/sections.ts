// The settings page's groups, as the list at its left names them, and which of them is being read.
import { useCallback, useEffect, useRef, useState } from 'react';
import { calm } from '../motion';

// In the order the page has them. Each is called `settings.<id>` in the locales.
export const SECTIONS = ['general', 'lock_screen', 'clock', 'components', 'fonts', 'displays', 'sound', 'performance', 'tray', 'plugins', 'system', 'about'] as const;
export type Section = (typeof SECTIONS)[number];

// How far under the top of the view a group's title is when the list brings it there, and how far
// down it may be and already count as the one being read.
const ABOVE = 20;
const READING = 96;

// Which group is being read: the last whose top is over a line across the view. The line is near the
// view's top, and over the last stretch of the page it goes down to the view's bottom, so that the
// short groups at the end, which can never come to the top, each have their turn.
// `tops` are the groups' tops from the start of the page, `view` the height shown and `page` the whole.
export function sectionAt(tops: number[], scrolled: number, view: number, page: number): number {
  const most = page - view;
  let line = READING;
  if (most > 0 && view > READING) {
    const last = Math.min(most, view - READING);
    const left = Math.min(Math.max(most - scrolled, 0), last);
    line += (view - READING) * (1 - left / last);
  }
  let at = 0;
  tops.forEach((top, i) => { if (top <= scrolled + line) at = i; });
  return at;
}

const groupsIn = (view: HTMLElement) => [...view.querySelectorAll<HTMLElement>('[data-section]')];

// The group being read in the view `ref` is given to. One chosen in the list, or pointed out on the
// page, stays the one until the person scrolls: near the page's end it cannot come to the top.
export function useSections() {
  const ref = useRef<HTMLDivElement>(null);
  const held = useRef(false);
  const [at, setAt] = useState<Section>(SECTIONS[0]);

  useEffect(() => {
    const view = ref.current;
    if (!view) return;
    const read = () => {
      if (held.current) return;
      const groups = groupsIn(view);
      const from = view.getBoundingClientRect().top - view.scrollTop;
      const tops = groups.map(g => g.getBoundingClientRect().top - from);
      const group = groups[sectionAt(tops, view.scrollTop, view.clientHeight, view.scrollHeight)];
      if (group) setAt(group.dataset.section as Section);
    };
    const release = () => { held.current = false; };
    const own = ['wheel', 'touchmove', 'pointerdown', 'keydown'] as const;
    view.addEventListener('scroll', read, { passive: true });
    own.forEach(e => view.addEventListener(e, release, { passive: true }));
    const resized = new ResizeObserver(read);
    resized.observe(view);
    return () => {
      view.removeEventListener('scroll', read);
      own.forEach(e => view.removeEventListener(e, release));
      resized.disconnect();
    };
  }, []);

  const hold = useCallback((section: Section) => {
    held.current = true;
    setAt(section);
  }, []);

  // Brings a group to the top and the focus to its title, so that Tab goes on from there. The first
  // is the page's start: the switch over it has no title, and no place in the list.
  const go = useCallback((section: Section) => {
    const view = ref.current;
    const group = view && groupsIn(view).find(g => g.dataset.section === section);
    if (!view || !group) return;
    hold(section);
    const top = section === SECTIONS[0] ? 0 : group.getBoundingClientRect().top - view.getBoundingClientRect().top + view.scrollTop - ABOVE;
    view.scrollTo({ top, behavior: calm() ? 'auto' : 'smooth' });
    group.querySelector<HTMLElement>('h2')?.focus({ preventScroll: true });
  }, [hold]);

  return { ref, at, go, hold };
}
