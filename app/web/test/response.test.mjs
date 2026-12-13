// A value that follows an input along a curve (src/editor/response.ts): read as keys, whichever of the format's two ways it
// is written in, held to the table the renderer is held to; changed, and written again with nothing else of it changed.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import table from '../../../tests/responsevalues.h';
import { applied, curveAt } from '../src/editor/curves.ts';
import { emptiest, followedBy, inputAt, landing, marksOf, placeOf, responseOf, responseWritten, settledKeys } from '../src/editor/response.ts';
import { resultAt } from '../src/editor/sheet.ts';

const scenes = [...table.matchAll(/R"\(([\s\S]*?)\)"/g)].map(m => JSON.parse(m[1])).map(({ scene, values }) => ({ scene, values, motion: scene.layers[0].motions[0] }));
const near = (a, b, off = 1e-3) => assert.ok(Math.abs(a - b) <= off * Math.max(1, Math.abs(b)), `${a}, not ${b}`);
const s = { settings: [{ id: 'much', kind: 'number', label: 'Much', default: '4', min: -20, max: 60, step: 0.5 }, { id: 'part', kind: 'number', label: 'Part', default: '0.5', min: 0, max: 1 }] };
const drive = (more = {}) => ({ kind: 'drive', property: 'glow-1.strength', by: 'audio.bass', from: '0.45', to: '0.92', ...more });
const keyed = (keys, more = {}) => ({ kind: 'keys', property: 'glow-1.strength', by: 'audio.bass', keys: keys.map(([at, value, ease]) => ({ at: String(at), value: String(value), ...(ease ? { ease } : {}) })), ...more });

test('the curve drawn is the one the renderer follows, in whatever its value is shown', () => {
  assert.ok(scenes.length >= 30);
  let checked = 0, drives = 0;
  for (const { scene, values, motion } of scenes) for (const factor of [1, 100, 1 / 3]) {
    const r = responseOf(motion, scene, factor);
    drives += +(motion.kind === 'drive');
    assert.ok(r.keys.every(k => k.at >= 0 && k.at <= 1));
    for (const [input, value] of values) {
      near(curveAt(r.keys, placeOf(r, input)) / factor, value);
      near(resultAt(scene, 'layer-1', 'x', 0, '300', { inputs: () => input })[0], value);
      checked++;
    }
  }
  assert.ok(drives >= 30 && checked >= 2000, `${drives} ${checked}`);
});

test('written again with nothing changed it is as it was, to the letter', () => {
  for (const { scene, motion } of scenes) for (const factor of [1, 100]) {
    const r = responseOf(motion, scene, factor), again = responseWritten(r, r.keys, scene);
    // Keys that are a straight line between two are what a drive is, and are written as one; all else comes back.
    if (motion.kind === 'keys' && motion.keys.length === 2 && !motion.keys[0].ease) {
      assert.equal(again.kind, 'drive');
      assert.deepEqual([again.from, again.to, again.range], [motion.keys[0].value, motion.keys[1].value, `${motion.keys[0].at} ${motion.keys[1].at}`]);
    } else assert.deepEqual(again, motion);
  }
  for (const m of [drive(), drive({ smoothing: '0.8' }), drive({ from: '$part' }), drive({ range: '0.9 0.10' }), drive({ range: '0 1' }), drive({ by: 'date.month' }), drive({ by: '$much' })])
    assert.deepEqual(responseWritten(responseOf(m, s, 100), responseOf(m, s, 100).keys, s), m);
});

test('a curve changed is the same where the renderer follows what is written of it', () => {
  // Every second key of each moved and bent, as the curve editor does it, written, and read back.
  for (const { scene, motion } of scenes) {
    const r = responseOf(motion, scene, 100), picked = new Map([['c', r.keys.filter((_, n) => n % 2 === 0).map(k => k.at)]]);
    const keys = applied([{ id: 'c', keys: r.keys, length: 1 }], { kind: 'move', picked, by: 0, dv: 1234 }).after.get('c');
    const bent = applied([{ id: 'c', keys, length: 1 }], { kind: 'ease', changes: [{ id: 'c', at: keys[0].at, ease: 'bezier', handles: [0.4, 500, 0.6, -700] }] }).after.get('c');
    for (const list of [keys, bent]) {
      const written = responseWritten(r, list, scene), read = responseOf(written, scene, 100);
      for (let x = r.low; x <= r.high; x += (r.high - r.low) / 37) near(curveAt(read.keys, placeOf(read, x)), curveAt(list, placeOf(r, x)));
      // What was not touched stays as it was written.
      if (motion.kind === 'keys') motion.keys.forEach((k, n) => { if (n % 2 && written.keys) assert.deepEqual([written.keys[n].at, written.keys[n].value], [k.at, k.value]); });
    }
  }
});

const change = (m, op, more = {}) => {
  const r = responseOf(m, s, 100), after = applied([{ id: 'c', keys: r.keys, length: 1 }], op).after.get('c');
  return responseWritten(r, settledKeys(r, op, after, 0), s, more);
};

test('two keys on a straight line are a drive, any others are keys', () => {
  // A key put into the line leaves it the line it was.
  const three = change(drive({ smoothing: '0.8' }), { kind: 'add', id: 'c', at: 0.4, v: [63.8], ease: 'auto' });
  assert.deepEqual(three, keyed([[0, 0.45], [0.4, 0.638], [1, 0.92]], { smoothing: '0.8' }));
  // Dragged down, it goes to what the panel could show; nothing happens before it.
  const bent = change(three, { kind: 'move', picked: new Map([['c', [0.4]]]), by: 0, dv: -18.63 });
  assert.equal(bent.keys[1].value, '0.45');
  // Taken away again, it is a drive again; as is one whose ease is made straight.
  assert.deepEqual(change(three, { kind: 'remove', picked: new Map([['c', [0.4]]]) }), drive({ smoothing: '0.8' }));
  const eased = change(drive(), { kind: 'ease', changes: [{ id: 'c', at: 0, ease: 'smooth' }] });
  assert.deepEqual(eased, keyed([[0, 0.45, 'smooth'], [1, 0.92]]));
  assert.deepEqual(change(eased, { kind: 'ease', changes: [{ id: 'c', at: 0, ease: 'linear' }] }), drive());
  // One key alone is a value that nothing changes, which a drive cannot say; nor can one be added to a value.
  assert.deepEqual(change(drive(), { kind: 'remove', picked: new Map([['c', [1]]]) }), keyed([[0, 0.45]]));
  const added = keyed([[0, 0], [1, 1]], { add: 'true', id: 'track-1', weight: '0.5' });
  assert.deepEqual(change(added, { kind: 'value', id: 'c', at: 1, v: [50] }), keyed([[0, 0], [1, 0.5]], { add: 'true', id: 'track-1', weight: '0.5' }));
});

test('a drive keeps the range it has, and has one where its ends are not the input\'s', () => {
  const up = { kind: 'value', id: 'c', at: 1, v: [80] };
  assert.deepEqual(change(drive(), up), drive({ to: '0.8' }));
  assert.deepEqual(change(drive({ range: '0 1' }), up), drive({ to: '0.8', range: '0 1' }));
  assert.deepEqual(change(drive({ range: '0.20 0.8' }), { kind: 'value', id: 'c', at: 0.2, v: [50] }), drive({ from: '0.5', range: '0.20 0.8' }));
  // The other way round: from is what it is at the highest.
  assert.deepEqual(change(drive({ range: '1 0.2' }), up), drive({ from: '0.8', range: '1 0.2' }));
  const move = (at, by) => ({ kind: 'move', picked: new Map([['c', [at]]]), by, dv: 0 });
  assert.deepEqual(change(drive(), move(0, 0.25)), drive({ range: '0.25 1' }));
  assert.deepEqual(change(drive({ range: '1 0.2' }), move(1, -0.1)), drive({ range: '0.9 0.2' }));
  assert.deepEqual(change(drive({ range: '0.25 1' }), move(0.25, -0.25)), drive());
  // Values stay within what the property takes.
  assert.equal(change(drive(), { kind: 'value', id: 'c', at: 1, v: [900] }, { high: 4 }).to, '4');
});

test('along another input a curve keeps its shape', () => {
  const m = keyed([[0, 1], [0.4, 1, 'auto'], [1, 2]], { smoothing: '0.2' }), shape = responseOf(m, s).keys.map(k => [+k.at.toFixed(4), k.v[0], k.ease]);
  for (const by of ['audio.level', 'clock.day', 'date.month', '$much', '$part']) {
    const to = followedBy(m, by, s);
    assert.equal(to.by, by);
    assert.equal(to.smoothing, by.startsWith('audio.') ? '0.2' : undefined);
    assert.deepEqual(responseOf(to, s).keys.map(k => [+k.at.toFixed(4), k.v[0], k.ease]), shape);
    assert.deepEqual(followedBy(to, 'audio.bass', s).keys, m.keys);
  }
  assert.deepEqual(followedBy(m, 'date.month', s).keys.map(k => k.at), ['1', '5.4', '12']);
  // A drive is over the whole of whatever it follows; over a part of it, the same part.
  assert.deepEqual(followedBy(drive({ smoothing: '0.8' }), '$much', s), drive({ by: '$much' }));
  assert.deepEqual(followedBy(drive({ range: '0.5 0.25' }), '$much', s), drive({ by: '$much', range: '20 0' }));
});

test('keys land on round points of the input, and those show under the curve', () => {
  const day = responseOf(drive({ by: 'clock.day' }), s), month = responseOf(drive({ by: 'date.month' }), s), much = responseOf(drive({ by: '$much' }), s), bass = responseOf(drive(), s);
  near(landing(day, s).snap(0.3) * 24 * 12, 86);
  near(inputAt(month, landing(month, s).snap(0.5)), 7);
  near(inputAt(much, landing(much, s).snap(0.3)), 4);
  near(landing(bass, s).snap(0.4043), 0.4);
  assert.deepEqual(marksOf(day, 300), [0, 0.25, 0.5, 0.75, 1]);
  assert.deepEqual(marksOf(month, 300), [1, 4, 7, 10]);
  assert.deepEqual(marksOf(much, 300), [-20, 0, 20, 40, 60]);
  // Keys past the ends of the input show too, and land where those within it do.
  const past = responseOf(keyed([[-0.125, 1], [0.5, 2], [1.25, 3]]), s);
  assert.deepEqual([past.low, past.high, past.keys.map(k => k.at)[0], past.keys.map(k => k.at)[2]], [-0.125, 1.25, 0, 1]);
  near(inputAt(past, landing(past, s).snap(placeOf(past, 0.4043))), 0.4);
  // Another key goes where there is the most room.
  near(emptiest(bass.keys), 0.5);
  near(emptiest(responseOf(keyed([[0, 1], [0.4, 1], [0.5, 1]]), s).keys), 0.75);
});
