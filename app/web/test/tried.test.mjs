// Values tried out for the exposed properties (src/editor/exposed.ts): once the native side has them, the stage is asked
// for again, which otherwise asks for nothing while it stands still.
import assert from 'node:assert/strict';
import { test } from 'node:test';

const sent = [];
Object.assign(globalThis, {
  window: globalThis,
  chrome: { webview: { postMessage: m => sent.push(m), addEventListener() {} } },
  addEventListener() {},
  removeEventListener() {},
});
const { exposed, openExposed, previewTook, tryNone, tryValue } = await import('../src/editor/exposed.ts');
const { stageClock, playStage } = await import('../src/editor/stageclock.ts');

test('a value tried out has the stage drawn again while it stands still', () => {
  playStage(false);
  let asked = 0;
  stageClock.subscribe(() => asked++);
  openExposed(true);
  for (const change of [() => tryValue('star', 'off'), () => tryValue('much', '0.5'), () => tryValue('star', null), tryNone, () => openExposed(false)]) {
    asked = 0;
    change();
    assert.equal(sent.at(-1).op, 'projectTry');
    // Not before the values are there.
    assert.equal(asked, 0);
    previewTook([]);
    assert.equal(asked, 1);
  }
  assert.deepEqual(sent.at(-1).values, {});
  assert.equal(exposed().preview, null);
});
