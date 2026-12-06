// When checks run: debounced, one at a time for a project, and once more after a request made
// while one runs.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Scheduler, Timers } from '../../scheduler';

// A clock moved by hand.
class Clock implements Timers {
  now = 0;
  private next = 1;
  private readonly pending = new Map<number, { at: number; callback: () => void }>();
  set(callback: () => void, ms: number): unknown {
    const id = this.next++;
    this.pending.set(id, { at: this.now + ms, callback });
    return id;
  }
  clear(handle: unknown): void {
    this.pending.delete(handle as number);
  }
  advance(ms: number): void {
    this.now += ms;
    for (const [id, t] of [...this.pending].sort((a, b) => a[1].at - b[1].at))
      if (t.at <= this.now) {
        this.pending.delete(id);
        t.callback();
      }
  }
}

const settle = () => new Promise((resolve) => setImmediate(resolve));

test('requests close together give one check', async () => {
  const clock = new Clock();
  const runs: string[] = [];
  const s = new Scheduler(async (root) => void runs.push(root), 400, clock);
  s.request('D:\\w\\clock');
  clock.advance(100);
  s.request('D:\\W\\Clock');
  clock.advance(399);
  assert.deepEqual(runs, []);
  clock.advance(1);
  await settle();
  assert.deepEqual(runs, ['D:\\W\\Clock']);
});

test('projects are checked apart', async () => {
  const clock = new Clock();
  const runs: string[] = [];
  const s = new Scheduler(async (root) => void runs.push(root), 400, clock);
  s.request('D:\\a');
  s.request('D:\\b');
  clock.advance(400);
  await settle();
  assert.deepEqual(runs.sort(), ['D:\\a', 'D:\\b']);
});

test('never two checks of a project at once; a request while one runs gives one more after it', async () => {
  const clock = new Clock();
  let running = 0;
  let most = 0;
  let runs = 0;
  const finish: Array<() => void> = [];
  const s = new Scheduler(
    () =>
      new Promise<void>((resolve) => {
        ++runs;
        most = Math.max(most, ++running);
        finish.push(() => {
          --running;
          resolve();
        });
      }),
    400,
    clock,
  );
  s.request('D:\\a');
  clock.advance(400);
  await settle();
  assert.equal(runs, 1);
  assert.equal(s.busy('D:\\a'), true);
  // Three saves while it runs: one more check, after it.
  s.request('D:\\a');
  s.request('D:\\a');
  s.request('D:\\a');
  clock.advance(1000);
  await settle();
  assert.equal(runs, 1);
  finish.shift()!();
  await settle();
  clock.advance(0);
  await settle();
  assert.equal(runs, 2);
  finish.shift()!();
  await settle();
  clock.advance(1000);
  await settle();
  assert.equal(runs, 2);
  assert.equal(most, 1);
  assert.equal(s.busy('D:\\a'), false);
});

test('a check that throws does not stop the next', async () => {
  const clock = new Clock();
  let runs = 0;
  const s = new Scheduler(
    async () => {
      ++runs;
      throw new Error('alc broke');
    },
    10,
    clock,
  );
  s.request('D:\\a');
  clock.advance(10);
  await settle();
  s.request('D:\\a');
  clock.advance(10);
  await settle();
  assert.equal(runs, 2);
});

test('after dispose nothing runs', async () => {
  const clock = new Clock();
  let runs = 0;
  const s = new Scheduler(async () => void ++runs, 10, clock);
  s.request('D:\\a');
  s.dispose();
  s.request('D:\\a');
  clock.advance(100);
  await settle();
  assert.equal(runs, 0);
});
