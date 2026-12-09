// What a display's shape is called (src/ratio.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { ratioLabel } from '../src/ratio.ts';

test('a display is called by the nearest usual shape', () => {
  assert.deepEqual([[1920, 1080], [2560, 1600], [3440, 1440], [5120, 1440], [1024, 768], [2256, 1504]].map(([w, h]) => ratioLabel(w, h)),
    ['16:9', '16:10', '21:9', '32:9', '4:3', '3:2']);
});
test('an upright one the other way round', () => {
  assert.deepEqual([[1080, 1920], [1600, 2560], [768, 1024]].map(([w, h]) => ratioLabel(w, h)), ['9:16', '10:16', '3:4']);
});
