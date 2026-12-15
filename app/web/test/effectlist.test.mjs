// What the Editor's effect browser lists and how (src/editor/effectlist.ts): groups, the search over every
// language's names, the small scene of a moving thumbnail, its moments and its name, and the arrow keys over tiles.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { groupOf, matches, openPart, stepTo, thumbDocument, thumbKey, thumbTiming } from '../src/editor/effectlist.ts';

const hair = { id: 'hair', group: 'motion', names: ['头发飘动', '頭髮飄動', 'Hair in the wind', '髪のなびき', 'hair', 'bend'],
  shows: { effect: { type: 'bend', values: { strength: 0.2, period: 4, waves: 0.35 } } } };
const glow = { id: 'glow', group: 'light', names: ['发光', 'Glow', 'glow'],
  shows: { effect: { type: 'glow', values: { strength: 0.3 }, rises: { name: 'strength', amplitude: 0.15, period: 5 } } } };
const tint = { id: 'tint', group: 'filter', names: ['着色', 'Tint', 'tint'], shows: { effect: { type: 'tint', values: { color: '#FFB27A', amount: 0.35 } } } };
const petals = { id: 'petals', group: 'particles', names: ['花瓣', 'Petals', 'petals'], shows: { particles: { preset: 'petals', values: { size: 30, color: '#FFFFFF' }, sprite: true } } };
const camera = { id: 'camera', group: 'camera', names: ['镜头缓移', 'camera'],
  shows: { camera: [{ kind: 'keys', property: 'scale', duration: 24, repeat: 'bounce', keys: [{ at: 0, value: 1.05, ease: 'smooth' }, { at: 24, value: 1.1 }] }, { kind: 'wander', property: 'x', amplitude: 26, period: 14 }] } };
const picture = { pixels: 'abc', full: true, focus: [0.4, 0.3] };

test('each effect is in its group, and one the browser does not know among the others', () => {
  assert.equal(groupOf('bend'), 'motion');
  assert.equal(groupOf('water'), 'distortion');
  assert.equal(groupOf('rays'), 'light');
  assert.equal(groupOf('grade'), 'filter');
  assert.equal(groupOf('hologram'), 'other');
});

test('an effect is found by any of its names in any language, its id or its type, whatever the case and width', () => {
  assert.ok(matches(hair, ''));
  assert.ok(matches(hair, '头发'));
  assert.ok(matches(hair, '頭髮'));
  assert.ok(matches(hair, 'HAIR'));
  assert.ok(matches(hair, 'ＢＥＮＤ'));
  assert.ok(matches(hair, 'hair wind'));
  assert.ok(!matches(hair, 'glow'));
  assert.ok(!matches(hair, 'hair glow'));
});

test('a thumbnail is the picture with the effect, nearer for what moves, and its value moving as it will', () => {
  const d = thumbDocument(hair, picture);
  assert.match(d, /^<scene format="3"/);
  assert.match(d, /<image id="picture"/);
  assert.match(d, /<layer id="layer" source="picture" full="true" fit="cover" scale="2.2" pivot="0.400 0.300"><effect id="fx" type="bend" strength="0.2" period="4" waves="0.35"\/><\/layer>/);
  // Light is shown on the whole picture, rising and falling as it is made to.
  const g = thumbDocument(glow, picture);
  assert.match(g, /fit="cover"><effect id="fx" type="glow" strength="0.3"\/><wave property="fx.strength" amplitude="0.15" period="5"\/><\/layer>/);
  // A layer of its own place, whole.
  assert.match(thumbDocument(tint, { ...picture, full: false }), /fit="contain"/);
  // Values are written as text, nothing of them as markup.
  assert.match(thumbDocument({ ...tint, shows: { effect: { type: 'tint', values: { color: '"><x', 'bad name': 1, amount: null } } } }, picture),
    /type="tint" color="&quot;&gt;&lt;x"\/>/);
  // On a fill, no picture.
  const f = thumbDocument(tint, { pixels: '', full: true, focus: [0.5, 0.5], fill: { color: '#336699', colors: null } });
  assert.doesNotMatch(f, /id="picture"/);
  assert.match(f, /<fill id="layer" full="true" color="#336699"><effect id="fx" type="tint"/);
});

test('falling things and the camera are on the whole picture', () => {
  const p = thumbDocument(petals, picture);
  assert.match(p, /<image id="sprite"/);
  assert.match(p, /<layer id="layer" source="picture" full="true" fit="cover"\/><particles preset="petals" size="30" color="#FFFFFF" source="sprite"\/>/);
  const c = thumbDocument(camera, picture);
  assert.match(c, /<camera><keys property="scale" duration="24" repeat="bounce"><key at="0" value="1.05" ease="smooth"\/><key at="24" value="1.1"\/><\/keys><wander property="x" amplitude="26" period="14"\/><\/camera>/);
});

test('a thumbnail shows one round of what repeats, quickly when it is long, and light that does not move once', () => {
  assert.deepEqual(thumbTiming(hair.shows), { from: 0, step: 4 / 24, frames: 24, play: 4 });
  assert.deepEqual(thumbTiming({ effect: { type: 'wave', values: { period: 2.4 } } }), { from: 0, step: 2.4 / 19, frames: 19, play: 2.4 });
  assert.deepEqual(thumbTiming(tint.shows), { from: 0, step: 0, frames: 1, play: 0 });
  const g = thumbTiming(glow.shows);
  assert.ok(Math.abs(g.frames * g.step - 5) < 1e-9);
  assert.equal(g.play, 4);
  const c = thumbTiming(camera.shows);
  assert.ok(Math.abs(c.frames * c.step - 24) < 1e-9);
});

test('a thumbnail is named anew when its picture or its scene changes, and only then', () => {
  const t = thumbTiming(hair.shows), d = thumbDocument(hair, picture);
  const a = thumbKey(hair, picture, d, t);
  assert.match(a, /^hair-[0-9a-f]{16}$/);
  assert.equal(thumbKey(hair, picture, d, t), a);
  assert.notEqual(thumbKey(hair, { ...picture, pixels: 'abd' }, d, t), a);
  assert.notEqual(thumbKey(hair, picture, d.replace('0.2', '0.3'), t), a);
});

test('the arrow keys go along a row and on to the next, and up and down a column', () => {
  // Two abreast, a third alone in a row, then a heading and two more.
  const box = (col, row, top = 0) => ({ left: col * 130, top: row * 110 + top, width: 120, height: 100 });
  const boxes = [box(0, 0), box(1, 0), box(0, 1), box(0, 2, 30), box(1, 2, 30)];
  assert.equal(stepTo(boxes, 0, 'ArrowRight'), 1);
  assert.equal(stepTo(boxes, 1, 'ArrowRight'), 2);
  assert.equal(stepTo(boxes, 2, 'ArrowLeft'), 1);
  assert.equal(stepTo(boxes, 0, 'ArrowLeft'), 0);
  assert.equal(stepTo(boxes, 4, 'ArrowRight'), 4);
  assert.equal(stepTo(boxes, 1, 'ArrowDown'), 2);
  assert.equal(stepTo(boxes, 0, 'ArrowDown'), 2);
  assert.equal(stepTo(boxes, 2, 'ArrowDown'), 3);
  assert.equal(stepTo(boxes, 4, 'ArrowUp'), 2);
  assert.equal(stepTo(boxes, 0, 'ArrowUp'), 0);
  assert.equal(stepTo(boxes, 3, 'Home'), 0);
  assert.equal(stepTo(boxes, 0, 'End'), 4);
});

test('a background is shown nearer where the layers over it leave it to be seen', () => {
  // Nothing over it: where its focus is.
  assert.deepEqual(openPart([], 2, [0.4, 0.6]), [0.4, 0.6]);
  // A figure on the right half: the left of it.
  const [x] = openPart([{ x: 0.4, y: 0.3, width: 0.4, height: 0.7 }], 2, [0.5, 0.5]);
  assert.ok(x < 0.4, String(x));
  // Covered everywhere alike: the focus still.
  assert.deepEqual(openPart([{ x: 0, y: 0, width: 1, height: 1 }], 2, [0.5, 0.5]), [0.5, 0.5]);
});

test('particles are shown on a stage a quarter as large, as large as on a display', () => {
  assert.match(thumbDocument(petals, picture), /<scene format="3" name="thumbnail" width="432" height="270">/);
  assert.match(thumbDocument(hair, picture), /width="1728" height="1080"/);
});
