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

// While a page with a stage is there (keys.ts useKeys).
export function watchKeyboard() {
  keyboardTo('');
  const at = (e: Event) => keyboardAt(e.target);
  // What is dragged (the stage, a value by its name) is pressed without the focus going there: what has it in another part
  // lets go of it, or it would go on taking the keys.
  const pressed = (e: Event) => {
    const has = document.activeElement, was = has && has !== document.body ? partOf(has) : null;
    keyboardAt(e.target);
    if (was && now.root && was.root !== now.root) (has as HTMLElement).blur();
  };
  window.addEventListener('pointerdown', pressed, true);
  window.addEventListener('focusin', at, true);
  return () => {
    window.removeEventListener('pointerdown', pressed, true);
    window.removeEventListener('focusin', at, true);
  };
}
