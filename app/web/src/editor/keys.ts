// The keys both pages with a stage take: a theme's in the first window, a project's in the Editor.
import { useEffect } from 'react';
import { edit, endGesture, liveSet, newGesture, pendingValues, pv, setValue } from '../preview';
import { getState, instOf, multiPanel, panelKey, panelOf, restack, select, stackItem } from '../store';
import { clamp, geometry, offsetLimits, roundTo, shownOffset, valueOf, wholePlacement } from './geometry';
import { restackFor } from './stacking';

// Keys on a page with a stage. Ctrl+Z / Ctrl+Y, Ctrl+] / Ctrl+[ anywhere but in a text box; Esc, Delete
// and the arrow keys act on the picture, never on a control in the panel or the toolbar.
export function useKeys() {
  useEffect(() => {
    const nudge = { at: 0, timer: 0, gesture: 0, ox: undefined as number | undefined, oy: undefined as number | undefined };
    const key = (e: KeyboardEvent) => {
      const s = getState();
      if (s.view !== 'theme' || !s.open || s.dialogs.length || s.lock || document.querySelector('[role="menu"], [role="dialog"], [role="listbox"]')) return;
      const target = e.target as HTMLElement;
      const tag = (target.tagName || '').toLowerCase(), type = (target as HTMLInputElement).type;
      const typing = (tag === 'input' && type !== 'range' && type !== 'color' && type !== 'checkbox') || tag === 'textarea' || target.isContentEditable;
      const mod = e.ctrlKey || e.metaKey, k = e.key.toLowerCase();
      if (mod && k === 'z' && !typing) { e.preventDefault(); edit(e.shiftKey ? 'redo' : 'undo'); return; }
      if (mod && k === 'y' && !typing) { e.preventDefault(); edit('redo'); return; }
      // Ctrl+] and Ctrl+[ draw the selected component or layer one further up or down, with Shift as far as
      // it may go; anywhere but in a text box, as undo is.
      const how = typing ? null : restackFor(e);
      if (how) {
        e.preventDefault();
        if (s.themePage === 'lock' && stackItem(s.sel.inst)) restack(s.sel.inst!, how);
        return;
      }
      if (typing || type === 'range' || target.closest?.('[data-own-keys], aside')) return;
      // Alt with an arrow is back (App.tsx), not a nudge.
      if (e.altKey) return;
      const sel = s.sel;
      if (e.key === 'Escape') { if (sel.part && sel.inst !== 'wallpaper') select(sel.inst, null); else select(null); return; }
      const inst = instOf(sel.inst);
      if (!inst) return;
      if (e.key === 'Delete' || e.key === 'Backspace') {
        e.preventDefault();
        // A plugin's part is not hidden: an instance the person added goes (Inspector.tsx PluginPartView).
        if (inst.id === 'wallpaper') {
          const part = inst.parts?.find(p => p.key === sel.part);
          if (part?.page) { if (part.removable) { select(null); edit('removePart', { instance: part.key }); } }
          else if (sel.part && !sel.part.startsWith('m:')) setValue(inst.id, sel.part + '.visible', 'false');
          return;
        }
        if ('base' in inst && inst.base) edit('visible', { instance: inst.id, on: false });
        else { select(null); edit('removeInstance', { instance: inst.id }); }
        return;
      }
      const step = e.shiftKey ? 1 : 0.1;
      const d = ({ ArrowLeft: [-step, 0], ArrowRight: [step, 0], ArrowUp: [0, -step], ArrowDown: [0, step] } as Record<string, number[]>)[e.key];
      if (!d || (multiPanel(inst.id) && !panelOf(sel))) return;  // several panels: the arrows move one at a time
      e.preventDefault();
      const pk = panelKey(sel), now = performance.now();
      if (now - nudge.at > 700) nudge.gesture = newGesture();
      nudge.at = now;
      // From where the panel is shown, and no further than keeps a quarter of it on its display.
      const pending = pendingValues(inst.id);
      const full = valueOf(inst.id, pk + '.anchor') === 'full';
      const g = pv.width && !full ? geometry(inst.id, pk, 1, { width: pv.width, height: pv.height }, s.screen) : null;
      const lim = g ? offsetLimits(g) : { x0: -50, x1: 50, y0: -50, y1: 50 }, from = g ? shownOffset(g) : null;
      const ox = clamp(roundTo(+(pending[pk + '.offset-x'] ?? nudge.ox ?? from?.ox ?? valueOf(inst.id, pk + '.offset-x')) + d[0], 0.1), lim.x0, lim.x1);
      const oy = clamp(roundTo(+(pending[pk + '.offset-y'] ?? nudge.oy ?? from?.oy ?? valueOf(inst.id, pk + '.offset-y')) + d[1], 0.1), lim.y0, lim.y1);
      nudge.ox = ox;
      nudge.oy = oy;
      let values: Record<string, string> = { [pk + '.offset-x']: String(ox), [pk + '.offset-y']: String(oy) };
      if (inst.id === 'wallpaper' && valueOf(inst.id, pk + '.anchor') === 'full') values[pk + '.anchor'] = 'center';
      if (g) values = wholePlacement(inst.id, pk, g, values);
      liveSet(inst.id, values, nudge.gesture);
      clearTimeout(nudge.timer);
      nudge.timer = window.setTimeout(() => { nudge.ox = nudge.oy = undefined; endGesture(); }, 600);
    };
    document.addEventListener('keydown', key);
    return () => document.removeEventListener('keydown', key);
  }, []);
}
