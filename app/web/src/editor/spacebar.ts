// The space bar on a page with a stage. Pressed, it plays and pauses the stage, wherever on the page the last click was: no
// list, button or switch that a click left the focus on takes it. Held with the pointer over the stage, a drag moves the
// stage instead, so there it plays only as it is let go, and not after a drag or a long hold.
//
// A control that was come to with the keyboard is pressed with it, as everywhere; so is a letter in a field.
import { useEffect, useRef, useState, type RefObject } from 'react';
import { getState } from '../store';
import { controlHas, covering } from './keyplace';

// Whether the page with the stage has the keys now.
export function pageTakes(): boolean {
  const s = getState();
  return s.view === 'theme' && !!s.open && !s.dialogs.length && !s.lock && !covering();
}

// Held longer than this it was meant for the stage, though nothing was dragged.
const TAP = 400;

export interface SpaceHost {
  over(): boolean;             // whether the pointer is over the stage
  hold(on: boolean): void;     // while it is held there
  busy(): boolean;             // something is being dragged
  play: (() => void) | null;   // plays or pauses, where there is something to
}
export interface SpacePress { code: string; repeat?: boolean; ctrlKey: boolean; altKey: boolean; metaKey: boolean; shiftKey: boolean; target: EventTarget | null; preventDefault(): void; stopPropagation(): void }

export function spacebar(host: () => SpaceHost, clock: () => number = () => performance.now()) {
  let held = false, down = false, tap = false, since = 0;
  const letGo = () => { if (held) host().hold(false); held = down = tap = false; };
  return {
    down(e: SpacePress) {
      if (e.code !== 'Space' || e.ctrlKey || e.altKey || e.metaKey || e.shiftKey) return;
      const h = host(), over = h.over();
      if (!down && (!pageTakes() || controlHas(e.target) || !(over || h.play))) return;
      e.preventDefault();
      e.stopPropagation();
      if (e.repeat || down) return;
      down = true;
      if (!over) return h.play!();
      held = true;
      tap = !h.busy();
      since = clock();
      h.hold(true);
    },
    up(e: SpacePress) {
      if (e.code !== 'Space' || !down) return;
      e.preventDefault();
      e.stopPropagation();
      const plays = held && tap && clock() - since < TAP ? host().play : null;
      letGo();
      plays?.();
    },
    // The stage was taken hold of while it was held.
    used() { tap = false; },
    gone: letGo,
  };
}

// For the stage in `well`: whether the space bar is held over it, as state and for handlers; `used` says that a drag began.
export function useSpacebar(well: RefObject<HTMLElement | null>, what: { busy(): boolean; play: (() => void) | null }) {
  const [on, setOn] = useState(false), held = useRef(false), over = useRef(false), now = useRef(what);
  now.current = what;
  const bar = useRef<ReturnType<typeof spacebar>>(null!);
  bar.current ??= spacebar(() => ({ ...now.current, over: () => over.current, hold: v => { held.current = v; setOn(v); } }));
  useEffect(() => {
    const b = bar.current, move = (e: PointerEvent) => { over.current = !!well.current?.contains(e.target as Node); };
    window.addEventListener('pointermove', move, true);
    window.addEventListener('pointerdown', move, true);
    window.addEventListener('keydown', b.down, true);
    window.addEventListener('keyup', b.up, true);
    window.addEventListener('blur', b.gone);
    return () => {
      b.gone();
      window.removeEventListener('pointermove', move, true);
      window.removeEventListener('pointerdown', move, true);
      window.removeEventListener('keydown', b.down, true);
      window.removeEventListener('keyup', b.up, true);
      window.removeEventListener('blur', b.gone);
    };
  }, []);
  return { on, held, used: bar.current.used };
}
