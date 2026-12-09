// Setting the wallpaper's focal point on the theme page's stage. The focal point row of the wallpaper
// section turns it on (setFocusing); while it is on, Canvas.tsx draws the marker at the focal point
// and a press or a drag anywhere on the stage puts the focal point there, and the arrow keys move it.
// Escape, the row's button again, a press anywhere off the stage and the row going away (the
// wallpaper settings closed, another fit chosen, a component selected) turn it off: the marker shows
// only while the wallpaper's settings are being worked on.
import { useSyncExternalStore } from 'react';
import { edit, newGesture } from '../preview';
import { getState } from '../store';
import { focusText } from '../focus';
import type { Focus } from '../types';

let on = false;
let version = 0;
const listeners = new Set<() => void>();
const notify = () => {
  version++;
  listeners.forEach(l => l());
};
const subscribe = (l: () => void) => {
  listeners.add(l);
  return () => listeners.delete(l);
};

export function useFocusing() {
  useSyncExternalStore(subscribe, () => version);
  return on;
}

export function setFocusing(value: boolean) {
  if (on === value) return;
  on = value;
  if (on) {
    window.addEventListener('keydown', onKey, true);
    window.addEventListener('pointerdown', onPressAnywhere, true);
  } else {
    window.removeEventListener('keydown', onKey, true);
    window.removeEventListener('pointerdown', onPressAnywhere, true);
  }
  notify();
}

// Writes a focal point: one step to undo, or with `gesture` one step with the edits before it.
export function writeFocus(focus: Focus, gesture?: number) {
  const f: Focus = [Math.min(1, Math.max(0, focus[0])), Math.min(1, Math.max(0, focus[1]))];
  return edit('focus', { value: focusText(f), ...(gesture ? { gesture } : {}) });
}

// The arrow keys move the focal point a hundredth of the wallpaper, a tenth with Shift; a run of
// presses close together is one step to undo.
// Within a run, each press moves on from where the last one put it, whether or not the native side
// has answered yet.
const nudge = { at: 0, gesture: 0, focus: [0.5, 0.5] as Focus };
// What Esc gives up first: the marker being dragged (FocusMark.tsx).
let dragged: (() => void) | null = null;
export const whileDragged = (giveUp: (() => void) | null) => { dragged = giveUp; };
function onKey(e: KeyboardEvent) {
  if (e.key === 'Escape') {
    e.preventDefault();
    e.stopPropagation();
    if (dragged) dragged();
    else setFocusing(false);
    return;
  }
  const dx = e.key === 'ArrowLeft' ? -1 : e.key === 'ArrowRight' ? 1 : 0, dy = e.key === 'ArrowUp' ? -1 : e.key === 'ArrowDown' ? 1 : 0;
  const target = e.target as HTMLElement;
  const tag = (target.tagName || '').toLowerCase();
  if ((!dx && !dy) || e.altKey || e.ctrlKey || e.metaKey || tag === 'input' || tag === 'textarea' || target.isContentEditable) return;
  const t = getState().open;
  if (!t) return;
  e.preventDefault();
  e.stopPropagation();
  const step = e.shiftKey ? 0.1 : 0.01, now = performance.now();
  if (now - nudge.at > 800) {
    nudge.gesture = newGesture();
    nudge.focus = t.focus;
  }
  nudge.at = now;
  nudge.focus = [Math.min(1, Math.max(0, nudge.focus[0] + dx * step)), Math.min(1, Math.max(0, nudge.focus[1] + dy * step))];
  writeFocus(nudge.focus, nudge.gesture);
}

// A press off the stage, and off the button that turns it on and off, is done with the focal point.
function onPressAnywhere(e: PointerEvent) {
  const target = e.target as Element | null;
  if (target?.closest?.('[data-stage], [data-focus-toggle]')) return;
  setFocusing(false);
}
