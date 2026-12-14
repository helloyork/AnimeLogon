// The outline of a theme's page (src/editor/Outline.tsx): there is one place to add a component, and a new one goes on
// top of everything, as under a layer it could be hidden whole.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser. Its clock, and the channel React takes its turns by, would keep the test from ending.
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} };
const sent = [];
Object.assign(globalThis, {
  window: globalThis,
  addEventListener() {},
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  cancelAnimationFrame: clearTimeout,
  MessageChannel: class { port1 = {}; port2 = { postMessage: () => setImmediate(() => this.port1.onmessage?.()) }; },
  chrome: { webview: { postMessage: m => sent.push(m), addEventListener() {} } },
});
const { createElement } = await import('react');
const { renderToStaticMarkup } = await import('react-dom/server.browser');
const { Outline } = await import('../src/editor/Outline.tsx');
const { addComponent, getState, setState, startAdding } = await import('../src/store.ts');

const clock = { id: 'clock', ref: 'clock', label: 'Clock', builtIn: true, visible: true };
const layers = ['wall', 'desks'].map(id => ({ id, name: id, picture: '' }));
const shown = (layers, stack) => {
  setState({
    lib: { themes: [] },
    open: {
      id: 'theme', room: 8, instances: [clock], layers, stack: stack.map(id => ({ id, lowest: 0, highest: stack.length - 1 })),
      wallpaper: { ref: 'w', name: 'W', kind: layers.length ? 'plugin' : 'image', meta: '' },
    },
  });
  // The rows and the buttons that add one, as they come down the list.
  return [...renderToStaticMarkup(createElement(Outline)).matchAll(/data-row="([^"]+)"|class="add-row"/g)].map(m => m[1] ?? '+');
};

test('a component is added in one place, over the topmost layer where there are layers', () => {
  assert.deepEqual(shown(layers, ['wall', 'clock', 'desks']), ['+', 'desks', 'clock', 'wall']);
  assert.deepEqual(shown([], ['clock']), ['clock', '+']);
});

test('a new component is sent with no place of its own, which is on top', () => {
  startAdding();
  assert.equal(getState().addUnder, false);
  sent.length = 0;
  addComponent('battery');
  const add = sent.find(m => m.op === 'add');
  assert.equal(add.component, 'battery');
  assert.ok(!('to' in add));
});
