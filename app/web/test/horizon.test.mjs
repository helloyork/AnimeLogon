// The horizon of the water effect as it is dragged on the stage (src/editor/horizon.ts), and what water is offered
// in (src/editor/strengths.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { gripsOf, heightAt, onStage, readHorizon, shifted, tilted, writeHorizon } from '../src/editor/horizon.ts';
import { strengthAt, strengthsOf } from '../src/editor/strengths.ts';

const near = (a, b) => a.forEach((v, i) => assert.ok(Math.abs(v - b[i]) < 2e-4, `${a} is not ${b}`));
const box = (left, top, right, bottom) => [{ x: left, y: top }, { x: right, y: top }, { x: right, y: bottom }, { x: left, y: bottom }];

test('the handles are inside the part of the line that is on the stage', () => {
  near(gripsOf(box(0, 0, 1000, 500), [0.5, 0.5], 1000, 500), [0.15, 0.85]);
  // A layer twice as wide as the stage, whose right half is on it.
  near(gripsOf(box(-1000, 0, 1000, 500), [0.5, 0.5], 1000, 500), [0.575, 0.925]);
  // A steep one leaves the stage at the bottom.
  near(gripsOf(box(0, 0, 1000, 500), [0, 2], 1000, 500), [0.075, 0.425]);
  // One above the stage has its handles at the stage's edge.
  near(gripsOf(box(0, 0, 1000, 500), [-0.5, -0.5], 1000, 500), [0.15, 0.85]);
  assert.deepEqual(onStage({ x: 150, y: -250 }, 1000, 500), { x: 150, y: 12 });
});
test('a handle tilts the line about the other one', () => {
  const grips = [0.2, 0.8], to = tilted([0.5, 0.5], grips, 1, 0.06);
  assert.ok(Math.abs(heightAt(to, 0.2) - 0.5) < 2e-4 && Math.abs(heightAt(to, 0.8) - 0.56) < 2e-4);
  near(tilted([0.5, 0.5], grips, 0, 0.06), [0.58, 0.48]);
  // Near level it is level.
  near(tilted([0.48, 0.58], grips, 1, -0.055, 0.01), [0.5, 0.5]);
  near(tilted([0.5, 0.5], grips, 1, 5), [-1, 2]);
});
test('the line is moved as it is, as far as the format takes it', () => {
  near(shifted([0.4, 0.6], 0.1), [0.5, 0.7]);
  near(shifted([0.4, 0.6], 9), [1.8, 2]);
  near(shifted([0.4, 0.6], -9), [-1, -0.8]);
  assert.equal(writeHorizon(readHorizon('0.58 0.6')), '0.58 0.6');
});
test('water is offered in strengths, also water made of the flow effect', () => {
  // As it is added it is the middle one.
  assert.equal(strengthAt(strengthsOf('water', 'water'), name => ({ strength: '0.5', speed: '1' })[name]), 1);
  assert.equal(strengthAt(strengthsOf('water', 'flow'), name => ({ speed: '0.06', amount: '0.008' })[name]), 1);
  assert.equal(strengthAt(strengthsOf('clouds', 'flow'), name => ({ speed: '0.05', amount: '0.014' })[name]), 1);
});
