// What a value of the Editor's picture is bound to, read from its motions and what is written for it
// (src/editor/binding.ts), whether it is changed from its default, and which presets an effect is offered in
// (src/editor/strengths.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { bindingOf, changedFrom, dataInputs, takesWhole } from '../src/editor/binding.ts';
import { presetsOf, strengthAt, strengthsOf } from '../src/editor/strengths.ts';

const m = (kind, more = {}) => ({ kind, property: 'glow.strength', ...more });

test('a value is bound to what sets it, before what moves it about', () => {
  assert.equal(bindingOf([], false), 'none');
  assert.equal(bindingOf([m('wave')], false), 'wave');
  assert.equal(bindingOf([m('wander')], false), 'wave');
  assert.equal(bindingOf([m('drive', { by: 'audio.bass' })], false), 'sound');
  assert.equal(bindingOf([m('drive', { by: 'clock.day' })], false), 'data');
  assert.equal(bindingOf([m('keys')], false), 'keys');
  // A wave on top of key frames or a drive: what sets it is what it is bound to.
  assert.equal(bindingOf([m('wave'), m('keys')], false), 'keys');
  assert.equal(bindingOf([m('wander'), m('drive', { by: 'audio.level' })], false), 'sound');
  // Keys along an input are a curve of what a drive is; those in a clip are key frames, whatever that follows.
  assert.equal(bindingOf([m('keys', { by: 'audio.bass' })], false), 'sound');
  assert.equal(bindingOf([m('wave'), m('keys', { by: 'clock.day' })], false), 'data');
  assert.equal(bindingOf([m('keys', { by: '$much' })], false), 'user');
  assert.equal(bindingOf([m('keys', { clip: 'clip-1' })], false), 'keys');
  assert.equal(bindingOf([m('keys', { by: 'clock.day', add: 'true', id: 'track-1' })], false), 'none');
  // A setting is the value itself.
  assert.equal(bindingOf([m('wave')], true), 'user');
});

test('only a wave leaves the value itself to be set', () => {
  assert.deepEqual(['none', 'wave', 'keys', 'sound', 'data', 'user'].map(takesWhole), [false, false, true, true, true, true]);
});

test('the data a value can follow are the numbers, less the sound and the time', () => {
  const data = [
    { name: 'time', words: [] }, { name: 'clock.day', words: [] }, { name: 'wake', words: [] }, { name: 'audio.bass', words: [] },
    { name: 'clock.period', words: ['dawn', 'day', 'dusk', 'night'] }, { name: 'date.month', words: [] },
  ];
  assert.deepEqual(dataInputs(data), ['clock.day', 'wake', 'date.month']);
});

test('a value is changed only where what is written differs from its default', () => {
  assert.equal(changedFrom(undefined, '1'), false);
  assert.equal(changedFrom('1', '1'), false);
  assert.equal(changedFrom('1.0', '1'), false);
  assert.equal(changedFrom('0.5', '1'), true);
  assert.equal(changedFrom('$amount', '1'), false);
  assert.equal(changedFrom('normal', 'normal'), false);
  assert.equal(changedFrom('add', 'normal'), true);
  assert.equal(changedFrom('#FFFFFF', '#000000'), true);
  assert.equal(changedFrom('', '0'), true);
});

test('presets are offered where two or more values go together', () => {
  assert.equal(presetsOf('bend', 'bend')?.length, 3);
  assert.equal(presetsOf('water', 'flow'), strengthsOf('water', 'flow'));
  // Of one value, its slider is the choice; the strengths still say what it most often is.
  assert.equal(presetsOf('breathe', 'breathe'), undefined);
  assert.ok(strengthsOf('breathe', 'breathe'));
  assert.equal(presetsOf('nothing', 'nothing'), undefined);
  const glow = presetsOf('glow', 'glow');
  assert.equal(strengthAt(glow, name => ({ strength: '0.3', radius: '0.04' })[name]), 1);
  assert.equal(strengthAt(glow, name => ({ strength: '0.31', radius: '0.04' })[name]), -1);
});
