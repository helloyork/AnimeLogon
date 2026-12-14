// The keys both pages with a stage take: a theme's in the first window, a project's in the Editor.
import { useEffect } from 'react';
import { edit, endGesture, liveSet, newGesture, pendingValues, pv, setValue } from '../preview';
import { getState, instOf, multiPanel, panelKey, panelOf, restack, select, setState, stackItem } from '../store';
import { cancelLine, drawn, dropPoint, endJoint, endLine } from './bonepointer';
import { areaTool, leaveArea, meshPainted, sizeArea } from './areatool';
import { boneTool, escapeBones } from './bonetool';
import { sizeBrush } from './weightbrush';
import { shapeKey, sizeSculpt } from './shapepointer';
import { repairBrush, sizeRepair } from './eyeslids';
import { eyeKey } from './eyespointer';
import { boneLayer } from './rig';
import { CAMERA, chosen, duplicateLayers, findLayer, groupLayers, isGround, restackLayer, sceneLayer, ungroupLayer } from './scene';
import { endNudge, nudgeLayers, pixelStep } from './scenepointer';
import { removeCamera, removeSelected } from './SceneView';
import { commandKey } from './commands';
import { covering, keyPlace, movePlace, typedInto, watchKeyboard } from './keyplace';
import { pageTakes } from './spacebar';
import { clamp, geometry, offsetLimits, roundTo, shownOffset, valueOf, wholePlacement } from './geometry';
import { restackFor } from './stacking';
import { stageTimed } from './Timeline';
import { headToStart, stepHead } from './clipview';
import { timelineKey } from './timelinekeys';
import { undoRedo } from './tools';
import { keyTracks } from './keying';
import { endPose, keyPose, nudgePose, posedBone } from './posing';

// Keys on a page with a stage (shortcuts.ts lists them). Ctrl+Z / Ctrl+Y, Ctrl+] / Ctrl+[, the space bar (spacebar.ts) and
// what is one command wherever it is pressed (commands.ts: the tools, the panels, the stage's time) are taken anywhere but
// in a text box; Esc, Delete and the arrow keys act on the picture, never on a control in the panel or the toolbar. Where nothing has the focus, they are for the part of the page pressed last (keyplace.ts): after the
// timeline, its own (timelinekeys.ts), and after the panel or a bar Delete is for nothing.
export function useKeys() {
  useEffect(() => {
    const { look, key } = pageKeys(), unwatch = watchKeyboard();
    window.addEventListener('keydown', look, true);
    document.addEventListener('keydown', key);
    return () => {
      unwatch();
      window.removeEventListener('keydown', look, true);
      document.removeEventListener('keydown', key);
    };
  }, []);
}
// `look` sees each key before anything else does, `key` takes it once nothing else has.
export function pageKeys() {
  const nudge = { at: 0, timer: 0, gesture: 0, ox: undefined as number | undefined, oy: undefined as number | undefined };
  // Whether something was open over the page as the key was pressed: one that closes it by the time it gets here
  // is not the page's (keyplace.ts covering). A popover of the panel's (.pop: how a value changes, a color) covers it for
  // every key but undo and redo, which go on with what was changed in it, and the space bar.
  let covered = false, popped = false;
  const look = (e?: KeyboardEvent) => {
    covered = covering();
    popped = !!document.querySelector('.pop[role="dialog"]');
    if (!e || popped || e.isComposing || !pageTakes() || !commandKey(e)) return;
    settle();
    e.preventDefault();
    e.stopPropagation();
  };
  // What the arrow keys moved is one step before whatever else is done.
  const settle = () => { endNudge(); endJoint(); endPose(); };
  const key = (e: KeyboardEvent) => {
    const s = getState();
    if (s.view !== 'theme' || !s.open || s.dialogs.length || s.lock || covered) return;
    const target = e.target as HTMLElement;
    const type = (target as HTMLInputElement).type, typing = typedInto(target);
    const mod = e.ctrlKey || e.metaKey, k = e.key.toLowerCase();
    if (!e.key.startsWith('Arrow') && e.key !== 'Shift') settle();
    if (mod && k === 'z' && !typing) { e.preventDefault(); undoRedo(e.shiftKey ? 'redo' : 'undo'); return; }
    if (mod && k === 'y' && !typing) { e.preventDefault(); undoRedo('redo'); return; }
    if (popped) return;
    // A number written with Enter is done with: the keys are the page's again, as after a click beside it.
    if (e.key === 'Enter' && typing && target.inputMode === 'decimal' && target.closest?.('.project')) return target.blur();
    const loose = target === document.body, del = e.key === 'Delete' || e.key === 'Backspace';
    // The arrow keys and K go on being for what had them before a button over the timeline was pressed.
    const inTimeline = loose && keyPlace() === 'timeline', moves = e.key.startsWith('Arrow') || (!mod && k === 'k');
    if (inTimeline && (!moves || movePlace() === 'timeline') && timelineKey(e)) return e.preventDefault();
    if (loose && del && (keyPlace() === 'panel' || keyPlace() === 'bar')) return;
    // Ctrl+] and Ctrl+[ draw the selected component or layer one further up or down, with Shift as far as
    // it may go; anywhere but in a text box, as undo is.
    const how = typing ? null : restackFor(e);
    if (how) {
      e.preventDefault();
      if (s.themePage === 'lock' && stackItem(s.sel.inst)) restack(s.sel.inst!, how);
      else if (findLayer(s.sel.inst)) restackLayer(s.sel.inst!, how);
      return;
    }
    // [ and ] without it, the size of the brush: also right after a click in the strip or on one of its sliders.
    if (!typing && !mod && !e.altKey && (e.code === 'BracketLeft' || e.code === 'BracketRight')) {
      const by = e.code === 'BracketRight' ? 1.15 : 1 / 1.15;
      if (areaTool().on || meshPainted()) sizeArea(by);
      else if (boneTool().on && boneTool().mode === 'weights') sizeBrush(by);
      else if (boneTool().on && boneTool().mode === 'shapes') (repairBrush().on ? sizeRepair : sizeSculpt)(by);
    }
    // Layers of a project's picture: these anywhere but in a text box, as undo is.
    const ids = chosen();
    if (!typing && mod && !e.altKey && ids.length && !ids.some(isGround)) {
      const act = k === 'd' ? () => duplicateLayers(ids) : k === 'g' && !e.shiftKey ? () => groupLayers(ids) : k === 'g' && sceneLayer(ids[0])?.kind === 'group' ? () => ungroupLayer(ids[0]) : null;
      if (act) {
        e.preventDefault();
        act();
        return;
      }
    }
    // A line of bones that is set point by point.
    if (!typing && drawn() && !target.closest?.('[data-own-keys], aside')) {
      if (e.key === 'Enter') void endLine();
      if (e.key === 'Enter' || (e.key === 'Backspace' && dropPoint()) || (e.key === 'Escape' && cancelLine())) return e.preventDefault();
    }
    if (!typing && type !== 'range' && (e.key === 'Delete' || e.key === 'Backspace') && target.closest?.('.layers, .well, body') && !target.closest?.('.inspector, [data-own-keys]')) {
      if (s.sel.inst === CAMERA) removeCamera();
      if (s.sel.inst === CAMERA || removeSelected(s.sel.part)) {
        e.preventDefault();
        return;
      }
    }
    // K: a key frame at the playhead for the value whose control has the focus in the panel, else where bones are posed
    // for the one that is picked (posing.ts keyPose), else for the tracks of the dope sheet (keying.ts keyTracks); on the dope sheet itself it is the sheet's.
    if (!typing && !mod && !e.altKey && k === 'k' && s.project?.scene && !target.closest?.('.timeline')) {
      const mark = markOf(target);
      if (mark) { if (!mark.disabled && mark.getAttribute('aria-pressed') !== 'true') mark.click(); }
      else if (!posing() || !keyPose()) keyTracks();
      e.preventDefault();
      return;
    }
    // The stage's time, where a project's picture moves: Home goes back to the start, comma and period a frame back
    // and on (Timeline.tsx). Wherever the focus is but in a text box, or on what takes the key itself: the list of
    // layers and the ruler, a slider, which Home takes to its start, and a list in the panel, which a comma opens to find
    // an entry (the timeline's own lists pass them on themselves).
    if (!typing && (type !== 'range' || e.key !== 'Home') && !mod && !e.altKey && !e.defaultPrevented && !target.closest?.('[role="combobox"]') && s.project && stageTimed()
      && (e.key === 'Home' || e.key === ',' || e.key === '.')) {
      e.preventDefault();
      if (e.key === 'Home') headToStart();
      else stepHead(e.key === ',' ? -1 : 1);
      return;
    }
    if (typing || type === 'range' || target.closest?.('[data-own-keys], aside') || (loose && movePlace() === 'timeline')) return;
    // The vertices of a shape that are picked, and the eye that is.
    if (!e.altKey && shapeKey(e)) return;
    if (!e.altKey && eyeKey(e, boneLayer())) return;
    // Alt with an arrow is back (App.tsx), not a nudge.
    if (e.altKey) return;
    const sel = s.sel;
    if (e.key === 'Escape') {
      if (areaTool().on) return leaveArea();
      if (escapeBones()) return;
      // Out of an effect to its layer, out of a layer to the group it is in, and then to nothing.
      const at = findLayer(sel.inst), group = at?.groups.at(-1);
      if (group && !sel.part) {
        setState({ inGroup: at!.groups.at(-2)?.id ?? null });
        select(group.id);
      } else if (sel.part && sel.inst !== 'wallpaper') select(sel.inst, null);
      else select(null);
      return;
    }
    // A pixel of the picture, ten with Shift; a thousandth of the frame, a hundredth with Shift, where there is none.
    const arrow = ({ ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] } as Record<string, number[]>)[e.key];
    // Where bones are posed, the one that is picked: a degree, or a pixel of the stage, ten with Shift.
    if (arrow && posing() && posedBone()) {
      const size = stageSize(), by = e.shiftKey ? 10 : 1;
      if (size) nudgePose({ x: arrow[0] * by, y: arrow[1] * by }, size);
      return e.preventDefault();
    }
    const px = pixelStep(), n = e.shiftKey ? 10 : 1, sx = px ? px.x * n : n / 1000, sy = px ? px.y * n : n / 1000;
    const d = ({ ArrowLeft: [-sx, 0], ArrowRight: [sx, 0], ArrowUp: [0, -sy], ArrowDown: [0, sy] } as Record<string, number[]>)[e.key];
    if (d && ids.length) {
      if (nudgeLayers(d[0], d[1])) e.preventDefault();
      return;
    }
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
    if (!d || (multiPanel(inst.id) && !panelOf(sel))) return;  // several panels: the arrows move one at a time
    e.preventDefault();
    // A component sits on the display, not on the picture: its offsets are percents of the display, which
    // move a tenth of a percent a press, a whole percent with Shift (a pixel of the picture would round away).
    const cs = e.shiftKey ? 1 : 0.1;
    const cd = ({ ArrowLeft: [-cs, 0], ArrowRight: [cs, 0], ArrowUp: [0, -cs], ArrowDown: [0, cs] } as Record<string, number[]>)[e.key];
    const pk = panelKey(sel), now = performance.now();
    if (now - nudge.at > 700) nudge.gesture = newGesture();
    nudge.at = now;
    // From where the panel is shown, and no further than keeps a quarter of it on its display.
    const pending = pendingValues(inst.id);
    const full = valueOf(inst.id, pk + '.anchor') === 'full';
    const g = pv.width && !full ? geometry(inst.id, pk, 1, { width: pv.width, height: pv.height }, s.screen) : null;
    const lim = g ? offsetLimits(g) : { x0: -50, x1: 50, y0: -50, y1: 50 }, from = g ? shownOffset(g) : null;
    const ox = clamp(roundTo(+(pending[pk + '.offset-x'] ?? nudge.ox ?? from?.ox ?? valueOf(inst.id, pk + '.offset-x')) + cd[0], 0.1), lim.x0, lim.x1);
    const oy = clamp(roundTo(+(pending[pk + '.offset-y'] ?? nudge.oy ?? from?.oy ?? valueOf(inst.id, pk + '.offset-y')) + cd[1], 0.1), lim.y0, lim.y1);
    nudge.ox = ox;
    nudge.oy = oy;
    let values: Record<string, string> = { [pk + '.offset-x']: String(ox), [pk + '.offset-y']: String(oy) };
    if (inst.id === 'wallpaper' && valueOf(inst.id, pk + '.anchor') === 'full') values[pk + '.anchor'] = 'center';
    if (g) values = wholePlacement(inst.id, pk, g, values);
    liveSet(inst.id, values, nudge.gesture);
    clearTimeout(nudge.timer);
    nudge.timer = window.setTimeout(() => { nudge.ox = nudge.oy = undefined; endGesture(); }, 600);
  };
  return { look, key };
}

const posing = () => boneTool().on && boneTool().mode === 'pose';
// The stage as large as it is shown.
function stageSize() {
  const r = document.querySelector('.stage')?.getBoundingClientRect();
  return r && { width: r.width, height: r.height };
}

// The key frame mark of the panel's row that `el` is in, if it has one (scenefields.tsx KeyMark): a row is its mark,
// its label and its control, in that order.
function markOf(el: HTMLElement): HTMLButtonElement | null {
  const mark = el.closest?.('.scene-props > .pctl')?.previousElementSibling?.previousElementSibling;
  return mark instanceof HTMLButtonElement && mark.classList.contains('key-mark') ? mark : null;
}
