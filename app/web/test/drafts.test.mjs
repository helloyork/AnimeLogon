// What is typed into the Feed page's fields is written without Enter: a moment after typing stops,
// not while an input method is composing, at once when the field is left, and when the page goes away
// or the window is hidden or closes (src/feed/drafts.ts). And words typed at a list's foot become an
// item (src/feed/items.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Draft, flushDrafts, PAUSE_MS } from '../src/feed/drafts.ts';
import { newItem } from '../src/feed/items.ts';

// A clock moved by hand.
class Clock {
  now = 0;
  next = 1;
  pending = new Map();
  set(callback, ms) {
    const id = this.next++;
    this.pending.set(id, { at: this.now + ms, callback });
    return id;
  }
  clear(handle) {
    this.pending.delete(handle);
  }
  advance(ms) {
    this.now += ms;
    for (const [id, t] of [...this.pending].sort((a, b) => a[1].at - b[1].at))
      if (t.at <= this.now) {
        this.pending.delete(id);
        t.callback();
      }
  }
}

// A field as the page keeps one: what it holds, what is written, and its Draft writing the one into
// the other. `type` is a key pressed; `leave` is the field's own handler when it is left.
function field(clock, written = '') {
  const f = {
    text: written,
    written,
    writes: [],
    draft: null,
    type(more) {
      f.text += more;
      f.draft.changed(f.text !== f.written);
    },
    save() {
      f.written = f.text;
      f.writes.push(f.text);
      f.draft.changed(false);
    },
    leave() {
      f.draft.forget();
      if (f.text !== f.written) f.save();
    },
  };
  f.draft = new Draft(() => f.save(), clock);
  return f;
}

test('words are written a moment after typing stops, without Enter', () => {
  const clock = new Clock();
  const f = field(clock);
  f.type('B');
  f.type('uy milk');
  clock.advance(PAUSE_MS - 1);
  assert.deepEqual(f.writes, []);
  clock.advance(1);
  assert.deepEqual(f.writes, ['Buy milk']);
  assert.equal(f.draft.pending, false);
  // Nothing more is written while nothing more is typed.
  clock.advance(PAUSE_MS * 5);
  assert.deepEqual(f.writes, ['Buy milk']);
});

test('each key pressed starts the pause again, so one write follows a burst of typing', () => {
  const clock = new Clock();
  const f = field(clock);
  for (const c of 'Call the bank') {
    f.type(c);
    clock.advance(PAUSE_MS / 2);
  }
  assert.deepEqual(f.writes, []);
  clock.advance(PAUSE_MS / 2);
  assert.deepEqual(f.writes, ['Call the bank']);
});

test('nothing is written while an input method is composing; the pause starts when it ends', () => {
  const clock = new Clock();
  const f = field(clock);
  f.draft.compose(true);
  f.type('mai');
  clock.advance(PAUSE_MS * 3);
  assert.deepEqual(f.writes, []);
  // The composition ends with the word chosen; no change comes after it.
  f.text = '买牛奶';
  f.draft.compose(false);
  clock.advance(PAUSE_MS - 1);
  assert.deepEqual(f.writes, []);
  clock.advance(1);
  assert.deepEqual(f.writes, ['买牛奶']);
});

test('leaving the field writes at once, and the pause then writes nothing more', () => {
  const clock = new Clock();
  const f = field(clock);
  f.type('Water the plants');
  f.leave();
  assert.deepEqual(f.writes, ['Water the plants']);
  clock.advance(PAUSE_MS * 2);
  assert.deepEqual(f.writes, ['Water the plants']);
});

test('words typed back to what is written are not written again', () => {
  const clock = new Clock();
  const f = field(clock, 'Tea');
  f.type('s');
  f.text = 'Tea';
  f.draft.changed(false);
  clock.advance(PAUSE_MS * 2);
  assert.deepEqual(f.writes, []);
});

test('Escape throws the words away: nothing is written', () => {
  const clock = new Clock();
  const f = field(clock);
  f.type('Oops');
  f.draft.forget();
  f.text = '';
  clock.advance(PAUSE_MS * 2);
  flushDrafts();
  assert.deepEqual(f.writes, []);
});

test('the page going away, or the window hidden or closing, writes every field still waiting', () => {
  const clock = new Clock();
  const a = field(clock);
  const b = field(clock, 'Old');
  const c = field(clock);
  a.type('First');
  b.type(' and new');
  flushDrafts();
  assert.deepEqual(a.writes, ['First']);
  assert.deepEqual(b.writes, ['Old and new']);
  assert.deepEqual(c.writes, []);
  // Written once: neither the pause nor another flush writes them again.
  clock.advance(PAUSE_MS * 2);
  flushDrafts();
  assert.deepEqual(a.writes, ['First']);
  assert.deepEqual(b.writes, ['Old and new']);
});

test('a flush writes even while an input method is composing', () => {
  const clock = new Clock();
  const f = field(clock);
  f.type('Done ');
  f.draft.compose(true);
  f.type('ka');
  flushDrafts();
  assert.deepEqual(f.writes, ['Done ka']);
});

test('a field whose words cannot be taken keeps them, unwritten, and is not tried again by a flush', () => {
  const clock = new Clock();
  let tries = 0;
  const draft = new Draft(() => { tries++; }, clock);
  draft.changed(true);
  clock.advance(PAUSE_MS);
  assert.equal(tries, 1);
  flushDrafts();
  assert.equal(tries, 1);
});

test('words typed at a list\'s foot become an item: its words, switches off, required fields at a value they take', () => {
  const words = { id: 'text', kind: 'text', label: 'Task' };
  const fields = [
    words,
    { id: 'done', kind: 'toggle', label: 'Done' },
    { id: 'list', kind: 'choice', label: 'List', required: true, options: [{ value: 'home', label: 'Home' }, { value: 'work', label: 'Work' }] },
    { id: 'count', kind: 'number', label: 'Count', required: true, hasMin: true, min: 1 },
    { id: 'when', kind: 'time', label: 'When', required: true },
    { id: 'note', kind: 'text', label: 'Note' },
  ];
  assert.deepEqual(newItem(fields, words, 'Buy milk '), { text: 'Buy milk ', done: false, list: 'home', count: 1, when: '09:00' });
  assert.deepEqual(newItem(fields, words, ''), { done: false, list: 'home', count: 1, when: '09:00' });
  // Nothing in it is a null, which a store cannot hold (app/src/storejson.h StoreValueOf).
  assert.ok(!JSON.stringify(newItem(fields, words, 'x')).includes('null'));
});
