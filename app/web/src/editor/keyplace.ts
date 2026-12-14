// Which part of the page the keyboard is with. A click on what takes no focus (a track's name, a panel's background, a
// button that gives the focus back) leaves it on the page itself, where a key alone does not say what it is meant for: it
// is meant for the part that was pressed last, or that the focus was in last.
//
// A bar of commands (a tool, play and pause) is pressed for what it does: the arrow keys and K stay with the part that had
// them before, so that a layer goes on being moved after play is pressed. Delete does not: in a bar there is nothing for it
// to delete, and what is selected elsewhere is not what it was pressed for.
export type Place = 'timeline' | 'list' | 'stage' | 'panel' | 'bar' | '';

// The parts, the inner ones first. What is open over the page (a menu, a dialog) and the edges between its parts are none,
// and leave the keyboard where it was.
const PARTS: [string, Place][] = [
  ['.exposed, .exposed-preview', 'panel'],
  ['.timeline', 'timeline'],
  ['.toolstrip, .subhead', 'bar'],
  ['aside', 'panel'],
  ['.layers', 'list'],
  ['.well', 'stage'],
];
interface At { place: Place; root: Element | null }
const NOWHERE: At = { place: '', root: null };
let now = NOWHERE, moves = NOWHERE;

function partOf(el: Element): At | null {
  for (const [selector, place] of PARTS) {
    const root = el.closest(selector);
    if (root) return { place, root };
  }
  return null;
}
// The keyboard goes to the part `el` is in.
export function keyboardAt(el: EventTarget | null) {
  const at = el && 'closest' in el ? partOf(el as Element) : null;
  if (!at) return;
  now = at;
  if (at.place !== 'bar' && !(el as Element).closest('.time-line')) moves = at;
}
// Taken to what is open in place of another part, without a press there.
export const keyboardTo = (place: Place) => { now = moves = { place, root: null }; };
// A part that is gone from the page has it no more.
const still = (at: At): Place => (at.root && !at.root.isConnected ? '' : at.place);
export const keyPlace = () => still(now);
export const movePlace = () => still(moves);

// Whether what has the focus is typed into, a text or a number, and keeps every key that means something there. A slider
// and a switch are inputs of the page as well, but nothing is written in them: the stage, undo and the rest have their
// keys there too. A slider still takes those that move it, which whoever has another use for one of them looks at itself.
const NOT_TYPED = ['range', 'checkbox', 'radio', 'color', 'button', 'file'];
export function typedInto(el: EventTarget | null): boolean {
  const { tagName = '', type = '', isContentEditable = false } = (el ?? {}) as Partial<HTMLInputElement>, tag = tagName.toLowerCase();
  return isContentEditable || tag === 'textarea' || (tag === 'input' && !NOT_TYPED.includes(type));
}

// Whether what has the focus was come to with the keyboard (Tab, the arrow keys) rather than left there by a click. Only
// then are the keys that press and change a control the control's own: after a click on a button, a list or a layer's row,
// the space bar plays and a letter takes a tool, as they do anywhere.
let byKeys = false, going = false;
const GOES = /^(Tab|Arrow.*|Home|End|Page.*)$/;
const PRESSED = 'button, input, select, summary, a[href], [role="button"], [role="combobox"]';
export function controlHas(el: EventTarget | null, controls = PRESSED): boolean {
  return typedInto(el) || (byKeys && !!(el as Element | null)?.closest?.(controls));
}

// Whether a button of the pointer is down: what it drags or draws is not to change under it.
let held = false;
export const pointerHeld = () => held;

// Whether something is open over the page that has the keys: a menu, a dialog, a list of choices. A popover of the panel's
// (.pop: how a value changes, a color) is not, nor a list that is part of the panel (a layer's shapes, its eyes), nor a
// closed field's, which stays in the page unseen while the field has the focus.
export const covering = () =>
  [...document.querySelectorAll('[role="menu"], [role="dialog"]:not(.pop), [role="listbox"]:not(aside [role="listbox"])')].some(e => e.checkVisibility());

// While a page with a stage is there (keys.ts useKeys).
export function watchKeyboard() {
  keyboardTo('');
  byKeys = going = held = false;
  const at = (e: Event) => {
    if (going) byKeys = true;
    keyboardAt(e.target);
  };
  const key = (e: KeyboardEvent) => { going = GOES.test(e.key); };
  // What is dragged (the stage, a value by its name) is pressed without the focus going there: what has it in another part
  // lets go of it, or it would go on taking the keys.
  const pressed = (e: Event) => {
    byKeys = going = false;
    held = true;
    const has = document.activeElement, was = has && has !== document.body ? partOf(has) : null;
    keyboardAt(e.target);
    if (was && now.root && was.root !== now.root) (has as HTMLElement).blur();
  };
  const letGo = () => { held = false; };
  window.addEventListener('pointerdown', pressed, true);
  window.addEventListener('pointerup', letGo, true);
  window.addEventListener('pointercancel', letGo, true);
  window.addEventListener('blur', letGo);  // the window's own: that of what had the focus does not bubble
  window.addEventListener('focusin', at, true);
  window.addEventListener('keydown', key, true);
  return () => {
    window.removeEventListener('pointerdown', pressed, true);
    window.removeEventListener('pointerup', letGo, true);
    window.removeEventListener('pointercancel', letGo, true);
    window.removeEventListener('blur', letGo);
    window.removeEventListener('focusin', at, true);
    window.removeEventListener('keydown', key, true);
  };
}
