// Which settings of a ready-made group its page shows (src/editor/readymade.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { inLook, shownIn } from '../src/editor/readymade.ts';

const plate = {
  opacity: '1', shape: 'plate', fill: 'acrylic', tint: '0.4', color: '#000000', radius: '0.3', padding_x: '0.6', padding_y: '0.4',
  blur: '1', saturation: '1.6', outline: '0', outline_color: '#FFFFFF', outline_width: '0.06', outline_glow: '0', drop: '0', wash: '1',
};
// As the program sends them (app/src/library.cpp).
const materials = {
  acrylic: ['color', 'blur', 'saturation'], clear: ['blur', 'saturation'], liquid: ['color', 'blur', 'saturation'], light: ['blur', 'saturation'],
  color: ['color', 'blur'], gradient: ['blur'], picture: ['color'],
};
const shown = (preset, values) =>
  shownIn({ id: 'g', preset, ...(preset === 'backdrop' && { materials }) }, Object.entries(values).map(([name, value]) => ({ id: 'g.' + name, value }))).map(st => st.id.slice(2));

test('a glow shows its strength, shape and color, and what the component adds', () => {
  assert.deepEqual(shown('backdrop', { ...plate, shape: 'glow', tint: undefined }).filter(n => n !== 'tint'), ['opacity', 'shape', 'color', 'wash']);
});

test('a ready-made glow shows the rest of it once it has a strength', () => {
  const glow = { strength: '0', radius: '0.3', softness: '0.5', spread: '0', whiten: '0', tint: 'own' };
  assert.deepEqual(shown('glow', glow), ['strength']);
  assert.deepEqual(shown('glow', { ...glow, strength: '1' }), Object.keys(glow));
});

test('a plate shows what its material uses', () => {
  const of = more => shown('backdrop', { ...plate, ...more });
  assert.ok(['color', 'blur', 'saturation', 'outline', 'drop'].every(n => of({}).includes(n)));
  assert.ok(!of({}).includes('outline_color') && of({ outline: '0.2' }).includes('outline_color'));
  assert.ok(!of({ fill: 'light' }).includes('color') && !of({ fill: 'gradient' }).includes('saturation'));
  assert.ok(!of({ fill: 'picture' }).includes('blur') && of({ fill: 'picture' }).includes('color'));
  assert.ok(!of({ blur: '0' }).includes('saturation'));
  // One of the component's own is a plate of one color.
  assert.ok(of({ fill: 'cover' }).includes('color') && of({ fill: 'cover' }).includes('blur') && !of({ fill: 'cover' }).includes('saturation'));
});

test('blending, and the date and its language, are rows of the Appearance card', () => {
  assert.deepEqual(['blend', 'datetime', 'backdrop', 'textstyle', undefined].filter(preset => inLook({ id: 'g', preset })), ['blend', 'datetime']);
});

test('settings left off the page hide nothing', () => {
  const { shape, fill, outline, ...rest } = plate;
  assert.ok(['color', 'saturation', 'outline_color', 'radius'].every(n => shown('backdrop', rest).includes(n)));
  assert.equal(shown('textstyle', { font: '', weight: '400' }).length, 2);
});
