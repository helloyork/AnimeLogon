// The time of a project's stage (src/editor/stageclock.ts): held, stepped, played on, and how it is written.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { FRAMES, onFrame, playStage, seekStage, setStageSpeed, stageClock, stageFor, stageHeld, readTime, stageReach, stageTime, stageToStart, stepStage, timeText } from '../src/editor/stageclock.ts';

const wait = ms => new Promise(ok => setTimeout(ok, ms));

test('the moment is written in minutes, seconds and hundredths, cut as a timecode is', () => {
  assert.equal(timeText(0), '00:00.00');
  assert.equal(timeText(3.2), '00:03.20');
  assert.equal(timeText(0.29), '00:00.29');
  assert.equal(timeText(1 / 30), '00:00.03');
  assert.equal(timeText(59.999), '00:59.99');
  assert.equal(timeText(754.5), '12:34.50');
  assert.equal(timeText(-1), '00:00.00');
});

test('a moment typed is read as it is written, or as seconds alone', () => {
  assert.equal(readTime('00:03.20'), 3.2);
  assert.equal(readTime('1:02.5'), 62.5);
  assert.equal(readTime('62.5'), 62.5);
  assert.equal(readTime(' 4.237100 '), 4.2371);
  assert.equal(readTime('0:01:00'), 60);
  assert.equal(readTime('3.'), 3);
  assert.equal(readTime('.5'), 0.5);
  assert.equal(readTime('1：30'), 90);
  for (const bad of ['', 'abc', '1:2:3:4', '-1', '1..2', '1:']) assert.equal(readTime(bad), null, bad);
});

test('a held moment stays where it is, and edits find it there', async () => {
  stageFor('a');
  seekStage(4.25);
  assert.ok(stageHeld());
  assert.equal(stageClock.held(), true);
  await wait(30);
  assert.equal(stageTime(), 4.25);
  assert.equal(stageClock.time(), 4.25);
  // The same project again, as the stage shows it after a resize or a selection: still held there.
  stageFor('a');
  assert.equal(stageTime(), 4.25);
});

test('a step goes from the nearest frame, and never before the start', () => {
  stageFor('b');
  seekStage(1.01);
  stepStage(1);
  assert.equal(stageTime(), 31 / FRAMES);
  stepStage(-2);
  assert.equal(stageTime(), 29 / FRAMES);
  seekStage(0);
  stepStage(-1);
  assert.equal(stageTime(), 0);
  assert.equal(onFrame(0.51), 15 / FRAMES);
  assert.equal(onFrame(-0.2), 0);
});

test('playing goes on from the moment held, at its speed; a step holds it', async () => {
  stageFor('c');
  seekStage(2);
  setStageSpeed(2);
  playStage(true);
  assert.ok(!stageHeld());
  await wait(100);
  const t = stageTime();
  assert.ok(t > 2.1 && t < 2.6, `${t}`);
  stepStage(1);
  assert.ok(stageHeld());
  assert.equal(stageTime(), (Math.round(t * FRAMES) + 1) / FRAMES);
});

test('the start keeps it playing or held, and forgets how far it went', async () => {
  stageFor('d');
  seekStage(30);
  assert.ok(stageReach() >= 30);
  stageToStart();
  assert.equal(stageTime(), 0);
  assert.ok(stageHeld());
  assert.equal(stageReach(), 0);
  playStage(true);
  stageToStart();
  assert.ok(!stageHeld());
});

test('another project starts at the start, playing at the usual speed, and the clock tells of every change', () => {
  stageFor('e');
  seekStage(7);
  setStageSpeed(0.5);
  let told = 0;
  const leave = stageClock.subscribe(() => told++);
  playStage(true);
  playStage(false);
  seekStage(3);
  leave();
  seekStage(4);
  assert.equal(told, 3);
  stageFor('f');
  assert.ok(!stageHeld());
  assert.ok(stageTime() < 0.5);
});
