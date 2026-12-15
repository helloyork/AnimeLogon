// The keyframe tracks of a project's scene and the edits that change them (src/editor/tracks.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { bake, keyCount, keyNear, keySet, keysMove, runOf, sameTrack, trackAdd, trackClip, trackOf, tracksOf } from '../src/editor/tracks.ts';

const keys = (property, at, more = {}) => ({ kind: 'keys', property, keys: at.map(a => ({ at: String(a), value: '0' })), ...more });
const scene = {
  name: 'Sea', width: 1920, height: 1080, length: 10, still: 0,
  clips: [{ id: 'clip-1', name: '', length: '0.5' }, { id: 'clip-2', name: 'Breath', by: 'clock.day' }],
  layers: [
    { id: 'layer-1', kind: 'layer', name: 'Sea', named: false, attributes: {}, mask: '', effects: [], motions: [keys('x', [0, 2, 4]), { kind: 'wave', property: 'y' }, keys('opacity', [0], { add: 'true', id: 'track-1', weight: '0.5' })],
      bones: [{ id: 'red-1', values: {}, sways: false, motions: [keys('rotation', [0, 0.25], { clip: 'clip-1' })] }] },
    { id: 'group-1', kind: 'group', name: 'Group', named: false, attributes: {}, mask: '', effects: [], motions: [],
      layers: [{ id: 'fill-1', kind: 'fill', name: 'Fill', named: false, attributes: {}, mask: '', effects: [], motions: [keys('x', [0, 3], { duration: '3' })] }] },
  ],
  camera: { motions: [keys('scale', [0, 1], { by: 'pointer.x' })] },
  assets: [], settings: [], chosen: null, clicks: null,
};

test('every track of keys is found, bones and layers in groups and the camera too', () => {
  const all = tracksOf(scene).map(t => `${t.ref.id}:${t.ref.property}${t.ref.track ? '+' + t.ref.track : ''}@${t.at}`);
  assert.deepEqual(all, ['layer-1:x@0', 'layer-1:opacity+track-1@2', 'layer-1/red-1:rotation@0', 'fill-1:x@0', '#camera:scale@0']);
  assert.equal(keyCount(scene), 3 + 1 + 2 + 2 + 2);
  assert.equal(trackOf(scene, { id: 'layer-1', property: 'opacity' }), null);
  assert.equal(trackOf(scene, { id: 'layer-1', property: 'opacity', track: 'track-1' })?.at, 2);
  assert.ok(sameTrack({ id: '#camera', property: 'scale' }, { id: '', property: 'scale' }));
});

test('keys run along their own duration, their clip, an input, or the main timeline', () => {
  const [x, , rotation, fillX, zoom] = tracksOf(scene).map(t => t.motion);
  assert.deepEqual(runOf(x, scene), { seconds: 10 });
  assert.deepEqual(runOf(rotation, scene), { seconds: 0.5 });
  assert.deepEqual(runOf(fillX, scene), { seconds: 3 });
  assert.deepEqual(runOf(zoom, scene), { input: 'pointer.x' });
  assert.deepEqual(runOf({ kind: 'keys', property: 'x', clip: 'clip-2' }, scene), { input: 'clock.day' });
  assert.equal(keyNear(x, 2.0004), 1);
  assert.equal(keyNear(x, 2.002), -1);
});

test('edits are written as the native side takes them, the camera by an empty id', () => {
  assert.deepEqual(keySet({ id: '#camera', property: 'scale' }, { at: 2, value: 1.1, ease: 'auto' }), { do: 'keySet', id: '', property: 'scale', at: 2, value: 1.1, ease: 'auto' });
  assert.deepEqual(keysMove([{ id: 'layer-1', property: 'opacity', track: 'track-1', at: [0] }], { by: 0.5 }),
    { do: 'keysMove', keys: [{ id: 'layer-1', property: 'opacity', track: 'track-1', at: [0] }], shift: 0.5, scale: 1, pivot: 0, value: 0 });
  assert.deepEqual(trackClip({ id: 'layer-1', property: 'x' }, ''), { do: 'trackClip', id: 'layer-1', property: 'x', clip: '', fit: false });
  assert.deepEqual(trackAdd('layer-1', 'x', { weight: 0.5 }), { do: 'trackAdd', id: 'layer-1', property: 'x', weight: 0.5 });
  assert.deepEqual(bake('#camera', 'x'), { do: 'bake', id: '', property: 'x' });
});
