// The keys that are one command wherever on the Editor's page they are pressed (shortcuts.ts has the keys themselves).
// They are taken before anything else sees them, so that a list or a button a click left the focus on does not make
// something else of them; typing, and a control come to with the keyboard, keep theirs. What a key does to the part of the
// page pressed last (Delete, Escape, the arrow keys) is in keys.ts.
import { t as tr } from '../i18n';
import { edit as editTheme } from '../preview';
import { getState, instOf, openDialog, select, setState, toast } from '../store';
import { areaRef, areaTool, leaveArea, meshPainted, setAreaTool, takeArea } from './areatool';
import { boneTool, leaveBones, MODES, modeOpen, setBoneMode, setBoneTool, takeBones } from './bonetool';
import { headNow, headToStart, openNow, seekHead, stepHead } from './clipview';
import { exposed } from './exposed';
import { keyBeside } from './keying';
import { controlHas, keyPlace, pointerHeld } from './keyplace';
import { canAnimate, chosen, duplicateLayers, findLayer, groundOf, hidden, scene, showLayers } from './scene';
import { frameRate } from './stageclock';
import { stageTimed } from './Timeline';
import { isPress, pressed, type Press, type Shortcut } from './shortcuts';

// What the page itself folds and unfolds (ProjectPage.tsx), while it is there.
export type Panels = Record<'left' | 'bottom' | 'right', () => void>;
let panels: Panels | null = null;
export function setPanels(p: Panels | null) { panels = p; }

// Shows what is selected, or hides it: layers, or a component.
export function showSelected(): boolean {
  const ids = chosen(), first = findLayer(ids[0] ?? null)?.layer;
  if (first) {
    void showLayers(ids, hidden(first.attributes));
    return true;
  }
  const inst = instOf(getState().sel.inst);
  if (!inst || !('visible' in inst)) return false;
  editTheme('visible', { instance: inst.id, on: !inst.visible });
  return true;
}

// The layers copied, by name: pasted, each is duplicated as it is then.
let copied: string[] = [];
const onLayers = () => keyPlace() !== 'timeline' && keyPlace() !== 'panel' && !boneTool().on && !areaTool().on;
const tools = () => !exposed().open;

// Each says whether it did anything: what did nothing leaves the key to whoever else wants it.
const COMMANDS: Partial<Record<Shortcut, (e: Press) => boolean>> = {
  'help': () => { openDialog({ kind: 'shortcuts' }); return true; },
  'preview': () => { setState({ lock: { theme: getState().project!.id } }); return true; },
  'panel.left': () => fold('left'),
  'panel.bottom': () => fold('bottom'),
  'panel.right': () => fold('right'),

  'tool.select': () => { if (!tools()) return false; leaveBones(); leaveArea(); return true; },
  'tool.cut': () => tools() && canAnimate() && !!takeArea('cut'),
  'tool.bones': () => tools() && canAnimate() && !!takeBones(),
  'tool.mask': () => tools() && !!areaRef('brush') && !!takeArea('brush'),
  'brush.swap': () => {
    if (areaTool().on || meshPainted()) setAreaTool({ way: areaTool().way === 'paint' ? 'erase' : 'paint' });
    else if (boneTool().on && boneTool().mode === 'weights') setBoneTool({ brush: boneTool().brush === 'raise' ? 'lower' : 'raise' });
    else return false;
    return true;
  },

  'time.start': () => stageTimed() && (headToStart(), true),
  'time.end': () => stageTimed() && (seekHead(openNow()?.high ?? scene()!.length), true),
  'time.back': () => stageTimed() && (stepHead(-1), true),
  'time.on': () => stageTimed() && (stepHead(1), true),
  'time.second': e => stageTimed() && (stepHead(e.code === 'Comma' ? -second() : second()), true),
  'key.before': () => toKey(-1),
  'key.after': () => toKey(1),

  'layer.all': () => {
    const s = scene(), ground = groundOf(s)?.id, ids = s?.layers.map(l => l.id).filter(id => id !== ground) ?? [];
    if (!ids.length || !onLayers()) return false;
    select(ids[0], null, ids.slice(1));
    return true;
  },
  'layer.hide': showSelected,
};
const fold = (side: keyof Panels) => { panels?.[side](); return !!panels; };
// A second, or of an input its tenth, an hour of a day: as on the ruler (Timeline.tsx).
const second = () => { const o = openNow(); return !o?.input ? frameRate() : o.input === 'clock.day' ? 12 : 10; };
function toKey(way: -1 | 1) {
  const at = stageTimed() ? keyBeside(way) : null;
  // Past the first or the last there is nothing to go to; the key is still this one's.
  if (at !== null && Math.abs(at - headNow()) > 1e-6) seekHead(at);
  return stageTimed();
}

// What of a control come to with the keyboard keeps a key: a list of choices those that find an entry in it, and what has a
// first and a last those that go there.
const CHOICES = 'select, [role="combobox"]', ENDS = `${CHOICES}, input, [role="slider"], [role="treeitem"], [role="radio"]`;

// True where the key was one of these and did what it does.
export function commandKey(e: Press & { target: EventTarget | null; repeat?: boolean }): boolean {
  const s = getState();
  // Not while something is dragged or painted: a tool or a layer taken away from under it would end it halfway.
  if (!s.project || s.open?.id !== s.project.id || pointerHeld()) return false;
  const typed = controlHas(e.target, /^(Home|End)$/.test(e.key) ? ENDS : CHOICES);
  // These are for where something is typed too.
  if (pressed(e, 'Ctrl+S')) {
    if (!e.repeat) toast(tr('project.saves_itself'));
    return true;
  }
  if (typed && !/^F\d+$/.test(e.key) && !e.ctrlKey) return false;
  if (boneTool().on && tools()) {
    const mode = MODES.find((_, i) => pressed(e, String(i + 1)));
    if (mode) {
      if (modeOpen(mode)) setBoneMode(mode);
      return true;
    }
  }
  if (onLayers() && !typed) {
    if (pressed(e, 'Ctrl+C') && chosen().length && !window.getSelection?.()?.toString()) {
      copied = chosen();
      return true;
    }
    const there = copied.filter(id => findLayer(id));
    if (pressed(e, 'Ctrl+V') && there.length) {
      void duplicateLayers(there);
      return true;
    }
  }
  for (const [id, run] of Object.entries(COMMANDS) as [Shortcut, (e: Press) => boolean][]) {
    if (!isPress(e, id)) continue;
    // In a field, Ctrl with a letter that means something to what is written there is the field's.
    if (typed && id === 'layer.all') return false;
    // Held down, only the steps through time go on.
    if (e.repeat && !id.startsWith('time.') && !id.startsWith('key.')) return true;
    return run(e);
  }
  return false;
}
