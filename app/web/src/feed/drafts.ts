// When the words typed into the Feed page's fields are written. A field writes what it holds when it
// is left or Enter is pressed, as the settings' fields do; it also writes it a moment after typing
// stops, and at once when the page goes away, the window is hidden or the window closes. So what is
// typed is kept without Enter, and the lock screen shows it even when the screen is locked straight
// from the field.
//
// A field keeps one Draft. After each change the field says whether what it holds differs from what
// is written; the Draft then calls the field's save after a pause. While an input method is composing
// (a word being put together from its sounds, as Chinese and Japanese are typed) the pause waits for
// the composition to end, so a half-typed word is not written. The field's save checks the words as it
// does when the field is left, but quietly: words it cannot take stay in the field, unwritten, and
// what is wrong with them is said when the field is left.

// How long after the last change the words are written.
export const PAUSE_MS = 1000;

// setTimeout and clearTimeout, or a clock moved by hand (test/drafts.test.mjs).
export interface Timers {
  set(callback: () => void, ms: number): unknown;
  clear(handle: unknown): void;
}
const windowTimers: Timers = {
  set: (callback, ms) => setTimeout(callback, ms),
  clear: handle => clearTimeout(handle as ReturnType<typeof setTimeout>),
};

// The Drafts holding words not yet written.
const waiting = new Set<Draft>();

// Writes what every field holds that is not written yet: the page is going away or being hidden.
export function flushDrafts() {
  for (const draft of [...waiting]) draft.now();
}

export class Draft {
  private timer: unknown = null;
  private composing = false;
  private dirty = false;

  // `save` writes what the field holds, quietly.
  constructor(private readonly save: () => void, private readonly timers: Timers = windowTimers, private readonly pause = PAUSE_MS) {}

  // After each change to the field: `dirty` says whether what it holds differs from what is written.
  changed(dirty: boolean) {
    this.stop();
    this.dirty = dirty;
    if (!dirty) {
      waiting.delete(this);
      return;
    }
    waiting.add(this);
    if (!this.composing) this.timer = this.timers.set(() => { this.timer = null; this.now(); }, this.pause);
  }

  // An input method's composition starting or ending. The pause starts again when it ends.
  compose(on: boolean) {
    this.composing = on;
    if (on) this.stop();
    else if (this.dirty) this.changed(true);
  }

  // Writes what the field holds, if it holds anything not written.
  now() {
    this.stop();
    if (!this.dirty) return;
    this.forget();
    this.save();
  }

  // Nothing is waiting any more: the field was left (its own handler writes), or what was typed was
  // thrown away.
  forget() {
    this.stop();
    this.dirty = false;
    waiting.delete(this);
  }

  // Whether words are waiting to be written.
  get pending() {
    return this.dirty;
  }

  private stop() {
    if (this.timer === null) return;
    this.timers.clear(this.timer);
    this.timer = null;
  }
}
