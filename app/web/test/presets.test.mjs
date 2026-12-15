// The author's own presets (src/editor/presetapply.ts): what one holds of a scene, what is left out of it, how it is put on
// another thing of its kind, and when that is said to be as the preset; and its small scene in the effect browser.
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser.
const stored = new Map();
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
  localStorage: { getItem: k => stored.get(k) ?? null, setItem: (k, v) => stored.set(k, v), removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  chrome: { webview: { postMessage() {}, addEventListener() {} } },
});
const { setState } = await import('../src/store.ts');
const { thumbDocument, thumbTiming } = await import('../src/editor/effectlist.ts');
const { NATURE } = await import('../src/editor/physics.ts');
const { defaultOf, fitted, put, saidAs, same, take, unset } = await import('../src/editor/presetapply.ts');
const { choosePreset, presetChosen } = await import('../src/editor/ownpresets.ts');
const { strandOf } = await import('../src/editor/strand.ts');
const { movesIn } = await import('../src/editor/PresetPick.tsx');
const { t: tr } = await import('../src/i18n.ts');

const number = (name, fallback) => ({ name, type: 'number', default: fallback, moves: true });
const catalog = {
  layers: {
    node: [number('x', '0'), number('opacity', '1'), { name: 'blend', type: 'enum', default: 'normal', moves: false }],
    particles: [{ name: 'preset', type: 'enum', default: '', moves: false }, number('rate', '10'), number('size', '8'), number('size-end', '8'), { name: 'emit', type: 'enum', default: 'area', moves: false },
      { name: 'emit-mask', type: 'asset', default: '', moves: false }, { name: 'source', type: 'asset', default: '', moves: false }],
    sway: [number('strength', '8'), number('period', '6'), number('lag', '0.35'), number('phase', '0'), number('seed', '0')],
    layer: [], fill: [], bone: [], shape: [],
  },
  effects: [{ type: 'bend', moves: true, params: [number('strength', '0.2'), number('period', '4'), { name: 'pivot', type: 'pair', default: '0.5 0', moves: false }, number('mix', '1')] }],
  presets: { petals: { rate: '14', size: '30' } },
  data: [], most: {},
};
const layer = (id, o = {}) => ({ id, kind: 'layer', name: id, named: false, attributes: {}, mask: '', effects: [], motions: [], ...o });
const scene = (layers, o = {}) => ({ width: 1920, height: 1080, length: 12, camera: { motions: [] }, assets: [], clips: [], settings: [], tracks: {}, rigs: {}, shapes: {}, physics: {}, layers, ...o });
const keys = (property, o = {}) => ({ kind: 'keys', property, keys: [{ at: '0', value: '0.1' }, { at: '12', value: '0.4', ease: 'smooth' }], ...o });
const hair = (o = {}) => ({ id: 'hair-1', name: '', type: 'bend', mask: 'mask-1', params: { strength: '0.3', pivot: '0.2 0.1' }, ...o });
const onEffect = (s, at = 0) => ({ kind: 'effect', layer: s.layers[at], effect: s.layers[at].effects[0] });

test('a preset of an effect holds its values and what moves them, and nothing of the picture', () => {
  const s = scene([layer('a', { effects: [hair({ params: { strength: '0.3', pivot: '0.2 0.1', hidden: 'true', when: '$x' } })], motions: [
    keys('x'), keys('hair-1.strength'), { kind: 'wave', property: 'hair-1.period', amplitude: '1', period: '3' }, { kind: 'wave', property: 'glow-1.strength', amplitude: '1', period: '3' },
  ] })]);
  const p = take(s, onEffect(s), catalog);
  assert.deepEqual(p.values, { strength: '0.3' });
  assert.equal(p.type, 'bend');
  assert.equal(p.as, 'hair');
  assert.deepEqual(p.motions.map(m => [m.kind, m.property]), [['keys', 'strength'], ['wave', 'period']]);
  assert.equal(p.length, '12');
});

test('what is left to the theme or follows it is kept as it is by default', () => {
  const settings = [{ id: 'wind', kind: 'number', label: 'Wind', default: '0.5', min: 0, max: 1 }, { id: 'speed', kind: 'number', label: 'Speed', default: '5', min: 0, max: 10 }];
  const s = scene([layer('a', { effects: [hair({ params: { strength: '$wind' } })], motions: [{ kind: 'drive', property: 'hair-1.period', by: '$speed', from: '2', to: '6' }] })], { settings });
  const p = take(s, onEffect(s), catalog);
  assert.deepEqual(p.values, { strength: '0.5', period: '4' });
  assert.deepEqual(p.motions, []);
  assert.ok(!JSON.stringify(p).includes('$'));
});

test('a curve along the sound goes as it is, and one along a setting where the setting is', () => {
  const settings = [{ id: 'speed', kind: 'number', label: 'Speed', default: '5', min: 0, max: 10 }];
  const along = (property, by) => ({ kind: 'keys', property, by, smoothing: '0.4', keys: [{ at: '0', value: '1' }, { at: by === '$speed' ? '10' : '1', value: '3' }] });
  const s = scene([layer('a', { effects: [hair()], motions: [along('hair-1.strength', 'audio.bass'), along('hair-1.period', '$speed')] })], { settings });
  const p = take(s, onEffect(s), catalog);
  assert.deepEqual(p.motions, [{ ...along('strength', 'audio.bass') }]);
  assert.equal(p.values.period, '2');
  assert.equal(p.length, undefined);
  assert.equal(movesIn(p), tr('moves.sound'));
  assert.equal(movesIn({ ...p, motions: [along('strength', 'clock.day')] }), tr('moves.data'));
  const to = scene([layer('b', { effects: [hair()] })]);
  assert.deepEqual(put(to, onEffect(to), p, catalog).find(e => e.do === 'motionAdd'), { do: 'motionAdd', id: 'b', motion: along('hair-1.strength', 'audio.bass') });
});

test('additive tracks go with what moves their weight and their names, muted ones do not', () => {
  const s = scene([layer('a', { effects: [hair()], motions: [
    keys('hair-1.strength', { add: 'true', id: 'track-4', clip: 'clip-2' }), keys('hair-1.strength', { add: 'true', id: 'track-5' }), { kind: 'wave', property: 'track-4.weight', amplitude: '0.5', period: '2' },
  ] })], { clips: [{ id: 'clip-2', name: 'Gust', length: '3', repeat: 'loop' }], tracks: { 'track-4': { name: 'Gusts', muted: false }, 'track-5': { name: '', muted: true } } });
  const p = take(s, onEffect(s), catalog);
  assert.deepEqual(p.clips, [{ id: 'c1', name: 'Gust', length: '3', repeat: 'loop' }]);
  assert.deepEqual(p.motions.map(m => [m.property, m.id, m.clip, m.name]), [['strength', 't1', 'c1', 'Gusts'], ['t1.weight', undefined, undefined, undefined]]);
  assert.equal(p.length, undefined);

  // Put on another: what that has goes first, the clip there is of that name and timing is used again.
  const to = scene([layer('b', { effects: [hair({ id: 'bend-2' })], motions: [keys('x'), keys('bend-2.strength', { add: 'true', id: 'track-9' }), keys('bend-2.period'), { kind: 'wander', property: 'bend-2.strength', amplitude: '1', period: '3' }] })],
    { clips: [{ id: 'clip-7', name: 'Gust', length: '3.0', repeat: 'loop' }] });
  const edits = put(to, onEffect(to), p, catalog);
  assert.deepEqual(edits.map(e => e.do), ['trackRemove', 'motionRemove', 'motionRemove', 'motionAdd', 'rename', 'motionAdd']);
  // Each by where it is once those before it are gone: the track is, then the last, then the one before.
  assert.deepEqual(edits.slice(1, 3).map(e => e.at), [2, 1]);
  assert.deepEqual([edits[3].motion.property, edits[3].motion.id, edits[3].motion.clip], ['bend-2.strength', 'track-10', 'clip-7']);
  assert.equal(edits[5].motion.property, 'track-10.weight');
  assert.ok(!JSON.stringify(edits).includes('mask') && !JSON.stringify(edits).includes('pivot'));
});

test('keys of a main timeline of another length keep their seconds, in a clip of that length', () => {
  const from = scene([layer('a', { effects: [hair()], motions: [keys('hair-1.strength')] })]), p = { ...take(from, onEffect(from), catalog), name: 'Breeze' };
  const same12 = fitted(p, from), other = fitted(p, { ...from, length: 20 });
  assert.equal(same12.motions[0].clip, undefined);
  assert.deepEqual(other.clips, [{ id: 'c1', name: 'Breeze', length: '12' }]);
  assert.equal(other.motions[0].clip, 'c1');
  const edits = put({ ...from, length: 20 }, onEffect(from), p, catalog);
  assert.deepEqual(edits.map(e => e.do), ['motionRemove', 'clipAdd', 'rename', 'motionAdd']);
  assert.equal(edits[3].motion.clip, 'clip-1');
});

test('a value left to whoever uses the theme stays theirs and begins at the preset', () => {
  const s = scene([layer('a', { effects: [hair({ params: { strength: '$wind' } })] })], { settings: [{ id: 'wind', kind: 'number', label: 'Wind', default: '0.5', min: 0, max: 0.8 }] });
  const edits = put(s, onEffect(s), { kind: 'effect', type: 'bend', values: { strength: '0.9', period: '3' }, clips: [], motions: [], life: [], pictures: [] }, catalog);
  assert.deepEqual(edits, [{ do: 'setting', id: 'wind', default: '0.8' }, { do: 'effectSet', effect: 'hair-1', values: { period: '3' } }]);
});

test('it is said to be as a preset until a value or a motion differs, however numbers are written', () => {
  const s = scene([layer('a', { effects: [hair({ params: { strength: '0.30', mix: '1' } })], motions: [keys('hair-1.period')] })]);
  const p = take(s, onEffect(s), catalog), plain = defaultOf(p, catalog);
  assert.ok(same(p, { ...p, values: { strength: '0.3' } }, plain));
  assert.ok(!same(p, { ...p, values: { strength: '0.31' } }, plain));
  assert.ok(!same(p, { ...p, motions: [] }, plain));
  assert.ok(!same(p, { ...p, motions: [{ ...p.motions[0], keys: [{ at: '0', value: '0.1' }, { at: '12', value: '0.5', ease: 'smooth' }] }] }, plain));
});

test('particles are put with their curves and pictures, and stay where they are and are born', () => {
  const life = { size: [{ at: '0', value: '0' }, { at: '1', value: '1' }] };
  const s = scene([layer('p', { kind: 'particles', attributes: { preset: 'petals', rate: '20', x: '50', emit: 'mask', 'emit-mask': 'mask-3', source: 'image-1 image-2' }, life })],
    { assets: [{ id: 'image-1', pixels: 'aa', width: 8, height: 8 }, { id: 'image-2', pixels: 'bb', width: 4, height: 4 }] });
  const of = { kind: 'particles', layer: s.layers[0] }, p = take(s, of, catalog);
  assert.deepEqual(p.values, { preset: 'petals', rate: '20', emit: 'area' });
  assert.deepEqual(p.pictures.map(i => i.pixels), ['aa', 'bb']);
  assert.deepEqual(p.life, [{ property: 'size', keys: life.size }]);
  const worn = [{ width: 8, height: 8, bytes: 'A' }, { width: 4, height: 4, bytes: 'B' }];
  // It has the pictures already: they are not given again.
  assert.deepEqual(put(s, of, p, catalog, { worn }).map(e => e.do), ['lifeSet', 'lifeSet']);
  const bare = scene([layer('q', { kind: 'particles', attributes: { preset: 'petals', size: '99', opacity: '0.5' } })]);
  const edits = put(bare, { kind: 'particles', layer: bare.layers[0] }, p, catalog, { worn });
  assert.deepEqual(edits.map(e => e.do), ['set', 'lifeSet', 'wear', 'wear']);
  assert.deepEqual(edits[0].values, { rate: '20', size: null, emit: 'area', opacity: null });
  assert.deepEqual(edits.slice(2).map(e => !!e.add), [false, true]);
});

test('a camera goes as far across another stage as it did across its own', () => {
  const s = scene([], { camera: { motions: [{ kind: 'wander', property: 'x', amplitude: '40', period: '9' }, { kind: 'keys', property: 'y', duration: '4', keys: [{ at: '0', value: '10', handles: '0 0 0.4 5' }] }, { kind: 'wave', property: 'rotation', amplitude: '2', period: '5' }] } });
  const p = take(s, { kind: 'camera' }, catalog), half = fitted(p, { length: 12, width: 960, height: 2160 });
  assert.equal(half.motions[0].amplitude, '20');
  assert.deepEqual(half.motions[1].keys[0], { at: '0', value: '20', handles: '0 0 0.4 10' });
  assert.equal(half.motions[2].amplitude, '2');
});

test("a strand's phase and seed stay its own, and physics is all of its numbers", () => {
  const bone = { id: 'lock-1', sways: true, values: { 'sway.strength': '12', 'sway.phase': '0.4', 'sway.seed': '7', rotation: '5' }, motions: [keys('rotation'), keys('sway.strength')] };
  const physics = Object.fromEntries(NATURE.map((n, i) => [n, (i + 1) / 10]));
  const s = scene([layer('a', { bones: [bone] })], { physics: { 'a/lock-1': { ...physics, tracks: [], loose: [], left: [] } } });
  const sway = take(s, { kind: 'sway', layer: s.layers[0], bone: 'lock-1' }, catalog);
  assert.deepEqual(sway.values, { strength: '12' });
  assert.deepEqual(sway.motions.map(m => m.property), ['strength']);
  const edits = put(s, { kind: 'sway', layer: s.layers[0], bone: 'lock-1' }, { ...sway, motions: [], values: { strength: '3' }, length: undefined }, catalog);
  assert.deepEqual(edits, [{ do: 'motionRemove', id: 'a/lock-1', at: 1 }, { do: 'boneSet', id: 'a/lock-1', values: { 'sway.strength': '3' } }]);

  const held = take(s, { kind: 'physics', layer: s.layers[0], bone: 'lock-1' }, catalog);
  assert.deepEqual(Object.keys(held.values), NATURE);
  // One it does not say is as it is by itself.
  const { [NATURE[0]]: _, ...rest } = held.values;
  const [set] = put(s, { kind: 'physics', layer: s.layers[0], bone: 'lock-1' }, { ...held, values: rest }, catalog, { name: 'Physics' });
  assert.equal(set.do, 'physicsSet');
  assert.deepEqual(set.values, { ...physics, [NATURE[0]]: null });
});

test('what sets the values of a preset of ours goes, and waves on them stay', () => {
  const s = scene([layer('a', { effects: [hair()], motions: [keys('hair-1.strength'), { kind: 'wave', property: 'hair-1.strength', amplitude: '1', period: '1' }, keys('hair-1.mix')] })]);
  assert.deepEqual(unset(s, onEffect(s), catalog, ['strength', 'period']), [{ do: 'motionRemove', id: 'a', at: 0 }]);
});

test('its tile has what moves it, its clips and its pictures, as text', () => {
  const p = { kind: 'effect', type: 'bend', values: {}, clips: [{ id: 'c1', name: '"><x', length: '3', repeat: 'bounce' }], life: [], pictures: [],
    motions: [keys('strength', { clip: 'c1' }), keys('strength', { add: 'true', id: 't1', name: 'Gusts', duration: '2' }), { kind: 'wave', property: 't1.weight', amplitude: '0.5', period: '2' }] };
  const entry = { id: 'own-1', group: 'mine', names: ['Breeze'], shows: { effect: { type: 'bend', values: { strength: '0.2' } } }, carries: p }, under = { pixels: 'abc', full: true, focus: [0.5, 0.5] };
  const d = thumbDocument(entry, under);
  assert.match(d, /<clips><clip id="c1" length="3" repeat="bounce"\/><\/clips>/);
  assert.match(d, /<keys clip="c1" property="fx\.strength"><key at="0" value="0\.1"\/>/);
  assert.match(d, /<wave amplitude="0\.5" period="2" property="t1\.weight"\/>/);
  assert.ok(!d.includes('Gusts') && !d.includes('<x') && !d.includes(' length="12"'));
  // Nearer, as the ready-made one is shown; there and back once.
  assert.match(d, /scale="2\.2"/);
  assert.equal(thumbTiming(entry.shows, p).step * thumbTiming(entry.shows, p).frames, 6);
  const fall = thumbDocument({ ...entry, shows: { particles: { preset: 'petals', values: {} } }, carries: { kind: 'particles', values: { preset: 'petals', rate: '9' }, clips: [], motions: [], life: [{ property: 'size', keys: [{ at: '0', value: '0' }] }], pictures: [{}, {}] } }, under);
  assert.match(fall, /<particles preset="petals" rate="9" source="worn-1 worn-2"><over-life property="size"><key at="0" value="0"\/><\/over-life><\/particles>/);
});

test('a strand of a preset comes round to where it began', () => {
  const ends = kind => {
    const { paths, seconds } = strandOf({ kind, values: kind === 'sway' ? { strength: '12', period: '6', swings: '3' } : { gravity: '0.5', inertia: '1' }, clips: [], motions: [], life: [], pictures: [] });
    assert.ok(paths.length > 10 && seconds > 0 && paths.every(p => !/NaN|Infinity/.test(p)));
    const x = p => +p.split('L').at(-1).split(' ')[0];
    const steps = paths.map((p, i) => Math.abs(x(p) - x(paths[(i + 1) % paths.length])));
    // The last step, back to the first frame, is no jump.
    assert.ok(steps.at(-1) <= Math.max(...steps.slice(0, -1)) + 1e-6);
    assert.ok(Math.max(...paths.map(x)) - Math.min(...paths.map(x)) > 2);
  };
  ends('sway');
  ends('physics');
});

test('with the values of several it is as the one chosen for it, or else as ours', () => {
  assert.equal(saidAs(['a', 'b'], 0, 'b'), 'b');
  assert.equal(saidAs(['a', 'b'], 0, ''), '0');
  assert.equal(saidAs(['a', 'b'], 0, 'c'), '0');
  assert.equal(saidAs(['a', 'b'], -1, 'c'), 'a');
  assert.equal(saidAs([], 2, 'a'), '2');
  assert.equal(saidAs([], -1, 'a'), '');
});

test('which one was chosen is kept by project and by what it was chosen for', () => {
  const on = (id, kind = 'sway') => ({ kind, layer: layer('a'), bone: id }), glow = { kind: 'effect', effect: { id: 'glow-1' } };
  setState({ project: { id: 'p1' } });
  choosePreset(on('bone-1-1'), 'x');
  choosePreset(on('bone-1-1', 'physics'), 'y');
  choosePreset(glow, 'z');
  assert.deepEqual([on('bone-1-1'), on('bone-1-1', 'physics'), on('bone-2-1'), glow].map(presetChosen), ['x', 'y', '', 'z']);
  setState({ project: { id: 'p2' } });
  assert.equal(presetChosen(glow), '');
  choosePreset(glow, 'x');
  setState({ project: { id: 'p1' } });
  // One of ours chosen there instead: nothing is kept of it, nor of a project that has none.
  choosePreset(glow, '');
  assert.equal(presetChosen(glow), '');
  for (const kind of ['sway', 'physics']) choosePreset(on('bone-1-1', kind), '');
  assert.deepEqual(JSON.parse(stored.get('editor.presets')), { p2: { 'effect glow-1': 'x' } });
  setState({ project: null });
});
