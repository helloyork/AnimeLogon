// Which group of the settings page is being read (src/settings/sections.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';

globalThis.matchMedia ??= () => ({ matches: false, addEventListener() {} });
const { sectionAt } = await import('../src/settings/sections');

// Groups of these heights one after the other, the first 170 down; the page ends 48 after the last.
const page = heights => {
  const tops = [];
  let y = 170;
  for (const h of heights) { tops.push(y); y += h; }
  return { tops, height: y + 48 };
};
const { tops, height } = page([190, 190, 370, 300, 190, 130, 700, 560, 160, 150, 230, 330]);
const last = tops.length - 1;

test('the page starts with its first group and ends with its last, whatever the window', () => {
  for (const view of [432, 752, 1032, 1392, 2112, 3000]) {
    assert.equal(sectionAt(tops, 0, view, height), 0, `top at ${view}`);
    assert.equal(sectionAt(tops, height - view, view, height), last, `end at ${view}`);
  }
});

test('scrolled from end to end, every group has its turn, in order', () => {
  for (const view of [432, 752, 1032, 1392, 2112]) {
    const seen = [];
    for (let y = 0; y <= height - view; y++) {
      const at = sectionAt(tops, y, view, height);
      if (seen.at(-1) !== at) seen.push(at);
    }
    assert.deepEqual(seen, tops.map((_, i) => i), `at ${view}`);
  }
});

test('a group brought to the top is the one being read, while the page goes on far enough below it', () => {
  const view = 752;
  tops.forEach((top, i) => {
    if (i && top - 20 < height - 2 * view) assert.equal(sectionAt(tops, top - 20, view, height), i);
  });
});

test('a page shown whole is at its first group', () => {
  assert.equal(sectionAt(tops, 0, height, height), 0);
  assert.equal(sectionAt(tops, 0, height + 500, height), 0);
  assert.equal(sectionAt([], 0, 700, 700), 0);
});
