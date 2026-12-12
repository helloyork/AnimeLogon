// The Editor's list of exposed properties (src/editor/exposedrows.ts): its rows in the theme page's order, where a
// setting or a group dragged among them goes, and the conditions one can be shown under.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { conditionFor, conditionOf, conditionSources, exposedRows, groupDrop, groupsOf, newOptionValue, settingDrop } from '../src/editor/exposedrows.ts';

const s = (id, more = {}) => ({ id, kind: 'number', label: id, default: '0', min: 0, max: 1, ...more });
const settings = [s('a'), s('b', { group: 'G' }), s('c'), s('d', { group: 'G' }), s('e', { group: 'H' })];
const keys = rows => rows.map(r => r.key).join(' ');

test('settings in no group come first, then each group with its own', () => {
  assert.equal(keys(exposedRows(settings, [{ label: 'H' }, { label: 'G' }])), 's:a s:c g:H s:e g:G s:b s:d');
  // A group the scene does not list, which a setting names, after those it does; one listed with none in it, empty.
  assert.deepEqual(groupsOf(settings, [{ label: 'Empty' }]), ['Empty', 'G', 'H']);
  const rows = exposedRows(settings, [], new Set(['G']));
  assert.equal(keys(rows), 's:a s:c g:G g:H s:e');
  assert.equal(rows.find(r => r.key === 'g:G').count, 2);
});

test('a setting dragged goes where the line is, counted without it', () => {
  const rows = exposedRows(settings);  // s:a s:c g:G s:b s:d g:H s:e
  assert.equal(settingDrop(rows, 'a', 0), null);
  assert.equal(settingDrop(rows, 'a', 1), null);
  assert.deepEqual(settingDrop(rows, 'a', 2), { group: '', at: 1 });
  // Under a group's row: first in it.
  assert.deepEqual(settingDrop(rows, 'a', 3), { group: 'G', at: 0 });
  assert.deepEqual(settingDrop(rows, 'b', 5), { group: 'G', at: 1 });
  assert.deepEqual(settingDrop(rows, 'd', 0), { group: '', at: 0 });
  assert.deepEqual(settingDrop(rows, 'e', 7), null);
  assert.deepEqual(settingDrop(rows, 'a', 7), { group: 'H', at: 1 });
  // Under a folded group's row: last in it.
  const folded = exposedRows(settings, [], new Set(['G']));  // s:a s:c g:G g:H s:e
  assert.deepEqual(settingDrop(folded, 'a', 3), { group: 'G', at: 2 });
});

test('a group dragged goes between groups', () => {
  const rows = exposedRows(settings);  // s:a s:c g:G s:b s:d g:H s:e
  assert.equal(groupDrop(rows, 'G', 2), null);
  assert.deepEqual(groupDrop(rows, 'G', 7), { line: 7, at: 1 });
  assert.deepEqual(groupDrop(rows, 'H', 1), { line: 2, at: 0 });
  assert.equal(groupDrop(rows, 'H', 4), null);
});

test('conditions are read and written as the format has them', () => {
  for (const [when, id, show] of [['$t', 't', 'on'], ['!$t', 't', 'off'], ['$c=night', 'c', 'night'], ['$c!=night', 'c', '!night']]) {
    assert.deepEqual(conditionOf(when), { id, show });
    assert.equal(conditionFor(id, show), when);
  }
  assert.equal(conditionOf(''), null);
  assert.equal(conditionOf('clock.day'), null);
  assert.equal(conditionFor('', 'on'), '');
});

test('a setting is shown only under a switch or a choice that is not shown under it', () => {
  const list = [s('n'), s('t', { kind: 'toggle', when: '$u' }), s('u', { kind: 'toggle' }), s('c', { kind: 'choice', when: '$t' }), s('x', { kind: 'toggle' })];
  assert.deepEqual(conditionSources(list, 'n').map(z => z.id), ['t', 'u', 'c', 'x']);
  // u: t is under u, and c under t.
  assert.deepEqual(conditionSources(list, 'u').map(z => z.id), ['x']);
  assert.deepEqual(conditionSources(list, 't').map(z => z.id), ['u', 'x']);
});

test('a new option has a value no other has', () => {
  assert.equal(newOptionValue([]), 'option-1');
  assert.equal(newOptionValue([{ value: 'option-2' }, { value: 'b' }]), 'option-3');
  assert.equal(newOptionValue([{ value: 'option-3' }, { value: 'option-2' }]), 'option-4');
});
