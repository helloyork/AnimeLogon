// What a display's shape is called (src/ratio.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { fitted, ratioLabel, SHAPES } from '../src/ratio.ts';

test('a display is called by the nearest usual shape', () => {
  assert.deepEqual([[1920, 1080], [2560, 1600], [3440, 1440], [5120, 1440], [1024, 768], [2256, 1504], [1280, 1024]].map(([w, h]) => ratioLabel(w, h)),
    ['16:9', '16:10', '21:9', '32:9', '4:3', '3:2', '5:4']);
});
test('an upright one the other way round', () => {
  assert.deepEqual([[1080, 1920], [1600, 2560], [768, 1024]].map(([w, h]) => ratioLabel(w, h)), ['9:16', '10:16', '3:4']);
});
test('the lock screen is previewed at shapes called what they are, an upright one among them', () => {
  assert.deepEqual(SHAPES.map(([w, h]) => ratioLabel(w * 120, h * 120)), SHAPES.map(s => s.join(':')));
  assert.ok(SHAPES.some(([w, h]) => w < h));
});
test('one is drawn with the pixels the display has for it', () => {
  assert.deepEqual(fitted(9 / 16, 2560, 1440), [810, 1440]);
  assert.deepEqual(fitted(32 / 9, 1920, 1080), [1920, 540]);
  assert.deepEqual(fitted(16 / 9, 3840, 2160), [2560, 1440]);
  for (const [a, b] of SHAPES) for (const [w, h] of [[3840, 2160], [2160, 3840], [1366, 768]]) assert.ok(Math.max(...fitted(a / b, w, h)) <= 3840);
  assert.deepEqual(fitted(9 / 16, 1080, Infinity), [1080, 1920]);
});
