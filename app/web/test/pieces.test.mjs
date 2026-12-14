// The stage has a place for every piece the native side can give a frame of the wallpaper in (src/media.tsx ScenePiece):
// without one, neither that piece nor the components over it would be shown.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import layers from '../../../common/include/animelogon/layers.h';
import wire from '../../../common/include/animelogon/pluginipc.h';

// The page without a browser. Its clock would keep the test from ending.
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
  requestAnimationFrame: f => setTimeout(f, 0),
  cancelAnimationFrame: clearTimeout,
  chrome: { webview: { postMessage: m => m, addEventListener() {} } },
});
const { MOST_PIECES } = await import('../src/media.tsx');

test('there is a place for every piece of a frame', () => {
  const number = (text, name) => Number(text.match(new RegExp(`\\b${name} = (\\d+)[;,]`))?.[1]);
  const slots = number(wire, 'kCoverChannels') * number(wire, 'kCovers'), divisions = number(layers, 'kMaxDivisions');
  assert.ok(slots > 0 && divisions > 0);
  assert.match(wire, /kLayerSlots = kCovers \* kCoverChannels|kLayerSlots = kCoverChannels \* kCovers/);
  assert.equal(MOST_PIECES, Math.max(slots, divisions));
});
