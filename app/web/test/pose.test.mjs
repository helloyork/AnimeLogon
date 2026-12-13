// Posing bones (src/editor/posing.ts, posemath.ts, bonetree.ts): the tree the bones make, how far the pointer turns or
// moves one in the frame of what it hangs from, what that writes, and going back to rest.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser; what it sends the native side is kept.
const posted = [];
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} };
Object.assign(globalThis, {
  window: globalThis,
  addEventListener() {},
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '?window=editor', href: 'https://app/' },
  document: { addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} }, querySelector: () => null, hidden: false, createElement: () => ({ style: {} }) },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  cancelAnimationFrame: clearTimeout,
  chrome: { webview: { postMessage: m => posted.push(m), addEventListener() {} } },
});
const { setState } = await import('../src/store.ts');
const { allBones, boneLabel, boneNamed, childrenOf, endsAt, isUnder, parentOf, parentsOf } = await import('../src/editor/bonetree.ts');
const { liesOf, moving, turning } = await import('../src/editor/posemath.ts');
const { restEdits, setterOf } = await import('../src/editor/posing.ts');
const { goneWith } = await import('../src/editor/bonehand.ts');
const clipview = await import('../src/editor/clipview.ts');
const { seekStage } = await import('../src/editor/stageclock.ts');
const { setBoneTool } = await import('../src/editor/bonetool.ts');
const { holdingTool } = await import('../src/editor/toolhold.ts');
const { stepOf } = await import('../src/editor/steps.ts');
const keying = await import('../src/editor/keying.ts');
const { resultAt } = await import('../src/editor/sheet.ts');
const { t } = await import('../src/i18n.ts');

const chain = (id, n, on = '', bone = 0, more = {}) => ({ id, name: id, named: false, stiff: true, on, bone, joints: Array.from({ length: n + 1 }, (_, i) => [0.5, i / n]), bones: Array(n).fill(''), ...more });
const chains = [chain('torso', 3), chain('bone-1', 1, 'torso', 1, { name: 'Arm', named: true }), chain('bone-2', 2, 'bone-1', 0, { bones: ['', 'Hand'] }), chain('bone-3', 1, 'torso', 2, { bones: ['Hat'] })];

test('a chain that begins at the end of the bone it hangs from is turned there by that bone', () => {
  const arm = chain('arm', 2, '', 0, { joints: [[0.5, 0.8], [0.5, 0.5], [0.5, 0.2]] });
  const at = (x, y, bone) => endsAt([arm, chain('hand', 1, 'arm', bone, { joints: [[x, y], [0.5, 0.1]] })], 'hand');
  assert.deepEqual(at(0.501, 0.2, 1), { chain: 'arm', at: 1 });
  assert.equal(at(0.501, 0.2, 0), null);
  assert.equal(at(0.6, 0.2, 1), null);
  assert.equal(endsAt([arm], 'arm'), null);
});
test('the bones of a chain whose name ends in a number are told apart from it', () => {
  assert.equal(boneLabel(chain('bone-7', 2, '', 0, { name: 'Bones 7' }), 1), 'Bones 7-2');
  assert.equal(boneLabel(chain('bone-7', 2, '', 0, { name: 'Hair' }), 1), 'Hair 2');
});
test('the bones make one tree, whatever chains they are in', () => {
  assert.equal(allBones(chains).length, 7);
  assert.deepEqual(parentOf(chains, { chain: 'bone-2', at: 1 }), { chain: 'bone-2', at: 0 });
  assert.deepEqual(parentOf(chains, { chain: 'bone-2', at: 0 }), { chain: 'bone-1', at: 0 });
  assert.equal(parentOf(chains, { chain: 'torso', at: 0 }), null);
  assert.ok(isUnder(chains, { chain: 'bone-2', at: 1 }, { chain: 'torso', at: 0 }));
  assert.ok(!isUnder(chains, { chain: 'bone-2', at: 1 }, { chain: 'torso', at: 2 }));
  assert.deepEqual(childrenOf(chains, { chain: 'torso', at: 1 }), [{ chain: 'torso', at: 2 }, { chain: 'bone-1', at: 0 }]);
  // Nothing hangs from itself or from what hangs from it.
  const can = parentsOf(chains, { chain: 'torso', at: 1 }).map(b => `${b.chain} ${b.at}`);
  assert.deepEqual(can, ['torso 0']);
  assert.deepEqual(boneNamed(chains, 'bone-2-2'), { chain: 'bone-2', at: 1 });
  assert.equal(boneNamed(chains, 'bone-2-3'), null);
  assert.equal(boneNamed(chains, 'shape:lid-1'), null);
  // By the person, by the chain where it is the only one, else by the chain and its place.
  assert.deepEqual([boneLabel(chains[0], 1), boneLabel(chains[1], 0), boneLabel(chains[2], 1), boneLabel(chains[3], 0)], ['torso 2', 'Arm', 'Hand', 'Hat']);
});

const square = { width: 100, height: 100 };
test('the pointer turns a bone by how far it goes round its head, and on past a half turn', () => {
  const go = turning([0.5, 0.5], null, square, [0.9, 0.5]);
  assert.ok(Math.abs(go([0.5, 0.9]) - 90) < 1e-9);
  assert.ok(Math.abs(go([0.1, 0.5]) - 180) < 1e-9);
  assert.ok(Math.abs(go([0.5, 0.1]) - 270) < 1e-9);
  assert.ok(Math.abs(go([0.9, 0.5]) - 360) < 1e-9);
  assert.ok(Math.abs(go([0.5, 0.1]) - 270) < 1e-9);
  // In a box that is wider than high, angles are those seen.
  assert.ok(Math.abs(turning([0.5, 0.5], null, { width: 200, height: 100 }, [0.75, 0.5])([0.75, 1]) - 45) < 1e-9);
  // Hung from one that is mirrored, it turns the other way round; from one turned a quarter, as far as ever.
  assert.ok(Math.abs(turning([0.5, 0.5], [-1, 0, 0, 1], square, [0.9, 0.5])([0.5, 0.9]) + 90) < 1e-9);
  assert.ok(Math.abs(turning([0.5, 0.5], [0, -1, 1, 0], square, [0.9, 0.5])([0.5, 0.9]) - 90) < 1e-9);
  // On the head itself it says nothing.
  const still = turning([0.5, 0.5], null, square, [0.9, 0.5]);
  assert.equal(still([0.5, 0.5]), 0);
});
test('a bone is moved in the frame of what it hangs from', () => {
  const near = (a, b) => a.every((v, i) => Math.abs(v - b[i]) < 1e-9);
  assert.ok(near(moving(null, square, [0.2, 0.2], [0.3, 0.1]), [0.1, -0.1]));
  // Its parent turned a quarter clockwise: down on the stage is along the parent's across.
  assert.ok(near(moving([0, -1, 1, 0], square, [0, 0], [0, 0.1]), [0.1, 0]));
  // Twice as long down: half as far.
  assert.ok(near(moving([1, 0, 0, 2], square, [0, 0], [0, 0.1]), [0, 0.05]));
  assert.deepEqual(liesOf([1, 0, 0, 1, 0.2, 0.3, 0, -1, 1, 0, 0.4, 0.5]), [{ m: [1, 0, 0, 1], head: [0.2, 0.3] }, { m: [0, -1, 1, 0], head: [0.4, 0.5] }]);
});

const keys = (property, at, values) => ({ kind: 'keys', property, keys: at.map((a, i) => ({ at: String(a), value: String(values[i]), ease: 'linear' })) });
const layer = {
  id: 'cut-1', kind: 'layer', name: 'Figure', named: true, attributes: { rig: 'rig-1' }, mask: '', effects: [], motions: [],
  bones: [
    { id: 'bone-1-1', values: { x: '0.1', 'scale-x': '$long' }, sways: true, motions: [keys('rotation', [0, 4], [0, 20]), { kind: 'drive', property: 'y', by: 'audio.bass', from: '0', to: '1' }] },
    { id: 'bone-2-1', values: {}, sways: false, motions: [keys('x', [1, 3], [0, 0])] },
    { id: 'bone-2-2', values: { rotation: '7' }, sways: false, motions: [] },
  ],
};
const scene = { name: 's', width: 1920, height: 1080, length: 12, still: 0, camera: { motions: [] }, assets: [], settings: [{ id: 'long', kind: 'number', label: 'L', default: '1' }], clips: [], shapes: {}, rigs: { 'rig-1': chains }, layers: [layer] };
setState({ project: { id: 'p', name: 'p', scene } });
const of = id => layer.bones.find(b => b.id === id);

test('what a pose sets follows the rules of key frames', () => {
  const s = (bone, property, auto, time) => { seekStage(time); return setterOf(scene, 'cut-1/' + bone, of(bone), property, auto); };
  // With key frames: at the playhead with automatic keying, and without it only where one is.
  const fresh = s('bone-1-1', 'rotation', true, 2);
  assert.equal(fresh.now, 10);
  assert.deepEqual(fresh.set(12.5), [{ do: 'keySet', id: 'cut-1/bone-1-1', property: 'rotation', at: 2, value: 12.5, ease: 'auto' }]);
  assert.equal(s('bone-1-1', 'rotation', false, 2), 'keys');
  assert.deepEqual(s('bone-1-1', 'rotation', false, 4).set(3), [{ do: 'keySet', id: 'cut-1/bone-1-1', property: 'rotation', at: 4, value: 3 }]);
  // Without any: the first one with automatic keying, the bone's fixed value without; back at rest that is not written.
  assert.deepEqual(s('bone-2-2', 'rotation', true, 2).set(9), [{ do: 'keySet', id: 'cut-1/bone-2-2', property: 'rotation', at: 2, value: 9, ease: 'auto' }]);
  assert.equal(s('bone-2-2', 'rotation', false, 2).now, 7);
  assert.deepEqual(s('bone-2-2', 'rotation', false, 2).set(9), [{ do: 'boneSet', id: 'cut-1/bone-2-2', values: { rotation: 9 } }]);
  assert.deepEqual(s('bone-2-2', 'rotation', false, 2).set(0), [{ do: 'boneSet', id: 'cut-1/bone-2-2', values: { rotation: null } }]);
  // Set by the sound or by whoever uses the theme, there is nothing to set.
  assert.equal(s('bone-1-1', 'y', true, 2), 'bound');
  assert.equal(s('bone-1-1', 'scale-x', true, 2), 'bound');
});

test('with a clip open a pose is keyed in the clip, on its own time', () => {
  const ref = { id: 'cut-1/bone-2-2', property: 'rotation' }, s = { ...scene, clips: [{ id: 'clip-1', name: '', length: '2', delay: '3' }, { id: 'clip-2', name: '', by: 'wake' }] };
  setState({ project: { id: 'p', name: 'p', scene: s }, open: { instances: [], wakeSeconds: 2 } });
  clipview.followScene(s);
  const set = () => setterOf(s, ref.id, of('bone-2-2'), 'rotation', true).set(9);
  clipview.openClip('clip-1');
  clipview.seekHead(0.5);
  assert.deepEqual(set(), [
    { do: 'keySet', ...ref, at: 0, value: 9, ease: 'auto' }, { do: 'trackClip', ...ref, clip: 'clip-1', fit: false },
    { do: 'keySet', ...ref, at: 0.5, value: 9, ease: 'auto' }, { do: 'keyRemove', ...ref, at: [0] },
  ]);
  // Along an input, at what the playhead holds it at; a bone keyed there is at that too.
  clipview.openClip('clip-2');
  clipview.seekHead(0.4);
  assert.deepEqual(set().slice(1, 3), [{ do: 'trackClip', ...ref, clip: 'clip-2', fit: false }, { do: 'keySet', ...ref, at: 0.4, value: 9, ease: 'auto' }]);
  const keyed = { id: 'bone-2-2', values: {}, motions: [{ kind: 'keys', property: 'rotation', clip: 'clip-2', keys: [{ at: '0', value: '0', ease: 'linear' }, { at: '1', value: '20', ease: 'linear' }] }] };
  const along = { ...s, layers: [{ ...layer, bones: [...layer.bones.filter(b => b.id !== 'bone-2-2'), keyed] }] };
  const there = setterOf(along, ref.id, keyed, 'rotation', true);
  assert.equal(there.now, 8);
  assert.deepEqual(there.set(9), [{ do: 'keySet', ...ref, at: 0.4, value: 9, ease: 'auto' }]);
  clipview.leaveClip();
  setState({ project: { id: 'p', name: 'p', scene }, open: null });
});

test('a key put in a stretch shaped by handles says nothing of how it goes on, so that the curve is cut there', () => {
  const ref = { id: 'cut-1/bone-2-2', property: 'rotation' }, key = (at, value, more) => ({ at: String(at), value: String(value), ...more });
  const bone = { id: 'bone-2-2', values: {}, motions: [{ kind: 'keys', property: 'rotation', keys: [key(0, 5, { ease: 'bezier', handles: '0.3 10 0.7 10' }), key(4, 5, { ease: 'smooth' }), key(8, 9, { ease: 'linear' })] }] };
  const s = { ...scene, layers: [{ ...layer, bones: [...layer.bones.filter(b => b.id !== 'bone-2-2'), bone] }] };
  const at = time => { seekStage(time); return setterOf(s, ref.id, bone, 'rotation', true).set(9); };
  assert.deepEqual(at(2), [{ do: 'keySet', ...ref, at: 2, value: 9 }]);
  assert.deepEqual(at(6), [{ do: 'keySet', ...ref, at: 6, value: 9, ease: 'auto' }]);
});

test('back to rest keeps the key frames there are, and leaves alone what rests or is bound', () => {
  const all = allBones(chains);
  seekStage(2);
  const on = restEdits(scene, layer, all, true);
  assert.deepEqual(on.edits, [
    { do: 'keySet', id: 'cut-1/bone-1-1', property: 'rotation', at: 2, value: 0, ease: 'auto' },
    { do: 'boneSet', id: 'cut-1/bone-1-1', values: { x: null } },
    { do: 'boneSet', id: 'cut-1/bone-2-2', values: { rotation: null } },
  ]);
  assert.equal(on.missed, false);
  const off = restEdits(scene, layer, all, false);
  assert.deepEqual(off.edits.map(e => e.do), ['boneSet', 'boneSet']);
  assert.equal(off.missed, true);
  assert.deepEqual(restEdits(scene, layer, [{ chain: 'bone-2', at: 0 }], true).edits, []);
});

test('what goes with a bone that is taken out is counted', () => {
  assert.deepEqual(goneWith(scene, layer, [{ chain: 'bone-1', at: 0 }]), { keys: 2, children: 1, on: { chain: 'torso', at: 1 } });
  assert.deepEqual(goneWith(scene, layer, [{ chain: 'torso', at: 0 }]), { keys: 0, children: 1, on: null });
  // A whole chain: those of it are not its children.
  assert.deepEqual(goneWith(scene, layer, allBones([chains[2]])), { keys: 2, children: 0, on: { chain: 'bone-1', at: 0 } });
});

test('undo names a bone as the list does, and how it sways by its chain', () => {
  const edit = e => stepOf('projectEdit', { edits: [e] }), bend = e => stepOf('projectRig', { layer: 'cut-1', edits: [e] });
  assert.equal(edit({ do: 'keySet', id: 'cut-1/bone-2-2', property: 'rotation', at: 2, value: 1 }), t('step.key_add', { name: 'Hand', what: t('param.bone.rotation') }));
  assert.equal(edit({ do: 'boneSet', id: 'cut-1/bone-2-1', values: { 'sway.strength': 3 } }), t('step.change', { name: 'bone-2' }));
  assert.equal(edit({ do: 'rename', id: 'rig-1/bone:bone-2-2', name: 'Palm' }), t('step.rename', { name: 'Hand' }));
  assert.equal(edit({ do: 'rename', id: 'rig-1/bone-1', name: 'Palm' }), t('step.rename', { name: 'Arm' }));
  assert.equal(bend({ do: 'drop', chain: 'bone-2', at: 0 }), t('step.remove', { name: 'bone-2-1' }));
  assert.equal(bend({ do: 'parent', chain: 'bone-2', at: 0, on: '', bone: 0 }), t('step.change', { name: 'bone-2' }));
});

test('the pose mode leaves the stage playing', () => {
  setBoneTool({ on: true, mode: 'pose' });
  assert.equal(holdingTool(), '');
  setBoneTool({ mode: 'weights' });
  assert.equal(holdingTool(), 'bones.weights');
  setBoneTool({ on: false, mode: 'adjust' });
});

// A bone whose rotation has keys, two additive tracks and a wave.
const key = (at, value) => ({ at: String(at), value: String(value), ease: 'linear' });
const overlaid = (more = {}) => {
  const bone = { id: 'bone-2-2', values: { x: '0.1' }, sways: false, motions: [
    { kind: 'keys', property: 'rotation', keys: [key(0, 10), key(8, 10)] },
    { kind: 'keys', property: 'rotation', add: 'true', id: 'track-1', weight: '0.5', keys: [key(0, 4), key(8, 4)] },
    { kind: 'keys', property: 'rotation', add: 'true', id: 'track-2', keys: [key(0, 3)] },
    { kind: 'wave', property: 'rotation', amplitude: '5', period: '4', phase: '0.1' },
    { kind: 'keys', property: 'x', add: 'true', id: 'track-3', keys: [key(0, 0.02)] },
  ] };
  const s = { ...scene, layers: [{ ...layer, bones: [...layer.bones.filter(b => b.id !== 'bone-2-2'), bone] }], ...more };
  setState({ project: { id: 'p', name: 'p', scene: s }, open: null });
  return { s, bone };
};
const turned = { id: 'cut-1/bone-2-2', property: 'rotation' }, onto = track => ({ ...turned, track });

test('posing goes into the track picked last, by what the bone changes, and counts what the others add once', () => {
  const { s, bone } = overlaid();
  seekStage(0);
  keying.keepTracks(null, true);
  const set = (auto = true) => setterOf(s, turned.id, bone, 'rotation', auto);
  // The one that sets the rotation, unless another is picked: what it has there itself, and what they come to together.
  assert.equal(keying.targetOf(turned, s), null);
  assert.deepEqual([set().now, set().total, set().per], [10, 15, 1]);
  assert.deepEqual(set().set(11), [{ do: 'keySet', ...turned, at: 0, value: 11 }]);
  keying.selectSheet(new Map(), [`${turned.id}|rotation|track-1`]);
  assert.equal(keying.isTarget(onto('track-1'), s), true);
  assert.equal(keying.isTarget(turned, s), false);
  assert.deepEqual([set().now, set().total, set().per], [4, 15, 2]);
  assert.deepEqual(set().set(6), [{ do: 'keySet', ...onto('track-1'), at: 0, value: 6 }]);
  // Where it has no key, automatic keying makes one; without it there is nothing to set.
  seekStage(2);
  assert.deepEqual(set().set(6), [{ do: 'keySet', ...onto('track-1'), at: 2, value: 6, ease: 'auto' }]);
  assert.equal(set(false), 'keys');
  seekStage(0);
  // Several tracks of it picked together leave it as it is; the value's own track picked takes it back.
  keying.selectSheet(new Map(), [`${turned.id}|rotation|track-2`, `${turned.id}|rotation|`]);
  assert.equal(keying.targetOf(turned, s).ref.track, 'track-1');
  keying.selectSheet(new Map(), [`${turned.id}|rotation|`]);
  assert.equal(keying.targetOf(turned, s), null);
});

test('back to rest, what takes the pose comes to nothing and the rest stays', () => {
  const { s } = overlaid();
  seekStage(0);
  keying.setTarget(onto('track-2'));
  assert.deepEqual(restEdits(s, s.layers[0], [{ chain: 'bone-2', at: 1 }], true).edits, [
    { do: 'keySet', ...onto('track-2'), at: 0, value: 0 }, { do: 'boneSet', id: turned.id, values: { x: null } },
  ]);
  keying.setTarget(turned);
});

test('a track that is muted or weighs nothing takes no pose; one played alone takes every one', () => {
  const muted = overlaid({ tracks: { 'track-1': { name: 'Wind', muted: true } } });
  seekStage(0);
  const set = ({ s, bone }) => setterOf(s, turned.id, bone, 'rotation', true);
  keying.setTarget(onto('track-1'));
  assert.equal(set(muted), 'muted');
  posted.length = 0;
  keying.setSolo(['track-1'], true);
  assert.deepEqual(posted.filter(m => m.op === 'projectSolo').map(m => m.tracks), [['track-1']]);
  assert.equal(set(muted).now, 4);
  // Alone, it is added to what is written: the bone stands at half of 4.
  assert.equal(set(muted).total, 2);
  keying.setTarget(turned);
  assert.equal(keying.targetOf(turned, muted.s).ref.track, 'track-1');
  keying.setSolo(['track-1'], false);
  assert.equal(keying.targetOf(turned, muted.s), null);
  const { s, bone } = overlaid();
  const none = { ...bone, motions: bone.motions.map(m => (m.id === 'track-1' ? { ...m, weight: '0' } : m)) }, still = { ...s, layers: [{ ...s.layers[0], bones: [none] }] };
  keying.setTarget(onto('track-1'));
  assert.equal(set({ s: still, bone: none }), 'weight');
  // Gone, it takes nothing, and takes it again when it is brought back.
  const without = { ...s, layers: [{ ...s.layers[0], bones: [{ ...bone, motions: bone.motions.filter(m => m.id !== 'track-1') }] }] };
  keying.setSolo(['track-1'], true);
  keying.keepTracks(without);
  assert.equal(keying.keying().solo.size, 0);
  assert.equal(keying.targetOf(turned, without), null);
  assert.equal(keying.targetOf(turned, s).ref.track, 'track-1');
});

test('whatever takes it, a bone is turned by as much as it is turned', () => {
  let seed = 7;
  const random = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  for (let n = 0; n < 200; n++) {
    const weight = +(0.05 + random() * 0.95).toFixed(2), time = +(random() * 7).toFixed(2), by = +(random() * 60 - 30).toFixed(1), track = ['', 'track-1', 'track-2'][Math.floor(random() * 3)];
    const { s, bone } = overlaid();
    bone.motions[1].weight = String(weight);
    seekStage(time);
    keying.setTarget(track ? onto(track) : turned);
    const set = setterOf(s, turned.id, bone, 'rotation', true), [edit] = set.set(set.now + by * set.per);
    assert.equal(edit.track ?? '', track);
    const m = bone.motions.find(x => x.property === 'rotation' && (x.id ?? '') === track), before = resultAt(s, turned.id, 'rotation', time, '0', { plain: true })[0];
    const there = m.keys.find(k => Math.abs(+k.at - edit.at) < 1e-3);
    if (there) there.value = String(edit.value);
    else m.keys = [...m.keys, { ...key(edit.at, edit.value), ease: 'auto' }].sort((a, b) => +a.at - +b.at);
    const after = resultAt({ ...s, layers: [{ ...s.layers[0], bones: [{ ...bone, motions: bone.motions.map(x => ({ ...x })) }] }] }, turned.id, 'rotation', time, '0', { plain: true })[0];
    assert.ok(Math.abs(after - before - by) < 1e-6, `${after} - ${before}, not ${by}`);
  }
  keying.setTarget(turned);
  setState({ project: { id: 'p', name: 'p', scene }, open: null });
});

test('undo names additive tracks, and says what was muted or made key frames', () => {
  overlaid({ tracks: { 'track-1': { name: 'Wind', muted: false } } });
  const edit = e => stepOf('projectEdit', { edits: [e] }), what = t('param.bone.rotation');
  assert.equal(edit({ do: 'keySet', ...onto('track-1'), at: 0, value: 1 }), t('step.key_change', { name: 'Hand', what: `${what} · Wind` }));
  assert.equal(edit({ do: 'trackMute', tracks: ['track-1'], muted: true }), t('step.track_mute', { name: 'Wind' }));
  assert.equal(edit({ do: 'trackMute', tracks: ['track-2'], muted: false }), t('step.track_unmute', { name: t('track.unnamed', { n: 2 }) }));
  assert.equal(edit({ do: 'rename', id: 'track-1', name: 'Breeze' }), t('step.rename', { name: 'Wind' }));
  assert.equal(edit({ do: 'trackRemove', ...onto('track-2') }), t('step.track_remove', { name: 'Hand', what: `${what} · ${t('track.unnamed', { n: 2 })}` }));
  assert.equal(edit({ do: 'bake', id: turned.id, property: 'rotation' }), t('step.bake', { name: 'Hand', what }));
  setState({ project: { id: 'p', name: 'p', scene }, open: null });
});
