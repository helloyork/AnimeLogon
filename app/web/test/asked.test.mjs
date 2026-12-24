// What is asked before components or a plugin come in is asked again of a page loaded again
// (app/src/host_page.cpp `ready`): one question, one dialog, whichever page got it first.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser: only what the store asks of one, and the native side's messages.
let hear = () => {};
// The page's clock would keep the test from ending.
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} };
Object.assign(globalThis, {
  window: globalThis,
  addEventListener() {},
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  chrome: { webview: { postMessage() {}, addEventListener: (type, f) => { if (type === 'message') hear = f; } } },
});
const { getState } = await import('../src/store.ts');
const say = data => hear({ data });
const ask = name => say({ type: 'capabilities', what: 'theme', count: 1, components: [{ name, description: '', items: [] }] });

test('a question asked again takes the place of the one that is open', () => {
  ask('Cover');
  const first = getState().dialogs[0].id;
  ask('Cover');
  assert.equal(getState().dialogs.length, 1);
  assert.notEqual(getState().dialogs[0].id, first);
});

test('a later question is the only one that can be answered', () => {
  ask('Weather');
  assert.deepEqual(getState().dialogs.map(d => d.components[0].name), ['Weather']);
});

test('whether a theme is replaced is asked once, of the theme last named', () => {
  say({ type: 'replaceTheme', name: 'Harbour' });
  say({ type: 'replaceTheme', name: 'Quay' });
  assert.deepEqual(getState().dialogs.filter(d => d.kind === 'replaceTheme').map(d => d.name), ['Quay']);
  getState().dialogs = getState().dialogs.filter(d => d.kind !== 'replaceTheme');
});

test('dialogs of other kinds stay', () => {
  say({ type: 'pluginWarning', plugins: [] });
  say({ type: 'pluginWarning', plugins: [] });
  assert.deepEqual(getState().dialogs.map(d => d.kind), ['capabilities', 'pluginWarning']);
});
