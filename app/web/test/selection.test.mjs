// Which layer a selection in the Editor is of (src/editor/selection.ts): the background's row selects nothing else,
// and every place that asks which layer is meant (the "+" menu's effects, the effect browser, the timeline's tracks,
// the mask and bone tools) is told the background.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { CAMERA, effectTarget, groundIn, holdersOf, layerOfSelection } from '../src/editor/selection.ts';

const layer = (id, kind = 'layer', more = {}) => ({ id, kind, name: id, named: false, attributes: {}, mask: '', effects: [], motions: [], ...more });
const scene = {
  name: 's', width: 1920, height: 1080, camera: { motions: [] }, assets: [], settings: [],
  layers: [
    layer('layer-1', 'layer', { attributes: { full: 'true' }, effects: [{ id: 'glow-1', type: 'glow', name: '', mask: '', params: {} }] }),
    layer('group-1', 'group', { layers: [layer('inner')] }),
    layer('particles-1', 'particles'),
    layer('cut-1'),
  ],
};

test('the background row, which selects nothing, is the background', () => {
  assert.equal(layerOfSelection(null, scene)?.id, 'layer-1');
  assert.equal(layerOfSelection('wallpaper', scene)?.id, 'layer-1');
  // One of its effects is selected by its id.
  assert.equal(layerOfSelection('layer-1', scene)?.id, 'layer-1');
  assert.equal(layerOfSelection('cut-1', scene)?.id, 'cut-1');
  assert.equal(layerOfSelection('inner', scene)?.id, 'inner');
});

test('a component, the camera and the theme settings are of no layer', () => {
  for (const inst of ['clock', CAMERA, '#theme']) assert.equal(layerOfSelection(inst, scene), undefined);
  assert.equal(layerOfSelection(null, null), undefined);
});

test('without a background that fills the picture the background row is of no layer', () => {
  const free = { ...scene, layers: [layer('layer-1'), layer('cut-1')] };
  assert.equal(groundIn(free), undefined);
  assert.equal(layerOfSelection(null, free), undefined);
});

test('an effect goes on the background while its row is selected, and on the lowest for particles or a component', () => {
  assert.equal(effectTarget(null, scene).id, 'layer-1');
  assert.equal(effectTarget('cut-1', scene).id, 'cut-1');
  assert.equal(effectTarget('particles-1', scene).id, 'layer-1');
  assert.equal(effectTarget('clock', scene).id, 'layer-1');
});

test('the timeline shows the background\'s tracks while its row or one of its effects is selected', () => {
  assert.deepEqual(holdersOf(null, [], scene), ['layer-1']);
  assert.deepEqual(holdersOf('layer-1', [], scene), ['layer-1']);
  // A layer's effect or chain of bones: the layer's.
  assert.deepEqual(holdersOf('cut-1', [], scene), ['cut-1']);
  assert.deepEqual(holdersOf('cut-1', ['cut-1', 'inner'], scene), ['cut-1', 'inner']);
  assert.deepEqual(holdersOf(CAMERA, [], scene), [CAMERA]);
  assert.deepEqual(holdersOf('clock', [], scene), []);
});
