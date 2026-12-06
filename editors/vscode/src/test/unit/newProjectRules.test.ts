// What New Project checks before it runs alc new.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { folderNameProblem, parseTemplates, suggestedName, targetProblem } from '../../newProjectRules';

test('the templates alc templates --json lists', () => {
  const out =
    '{"templates":[{"name":"minimal","kind":"component","about":"The smallest component.","files":["component.alc"]},' +
    '{"name":"theme","kind":"theme","about":"A theme package folder.","files":["components/weekday.xml","theme.xml"]}]}\r\n';
  assert.deepEqual(parseTemplates(out), [
    { name: 'minimal', kind: 'component', about: 'The smallest component.', files: ['component.alc'] },
    { name: 'theme', kind: 'theme', about: 'A theme package folder.', files: ['components/weekday.xml', 'theme.xml'] },
  ]);
  assert.equal(parseTemplates('alc cannot find AnimeLogon'), undefined);
  assert.deepEqual(parseTemplates('{"templates":[{"name":""},{"kind":"theme"}]}'), []);
});

test('names Windows takes', () => {
  for (const name of ['my-clock', 'Clock 2', 'été', '时钟', 'a.b', 'console', 'com10', 'nul-ish']) assert.equal(folderNameProblem(name), undefined, name);
});

test('names Windows refuses', () => {
  for (const name of ['', '   ', 'a/b', 'a\\b', 'a:b', 'a*b', 'a?b', 'a"b', 'a<b', 'a>b', 'a|b', 'tab\there', 'dot.', 'space ', '.', '..'])
    assert.ok(folderNameProblem(name), JSON.stringify(name));
  for (const name of ['CON', 'con', 'Nul', 'aux.txt', 'COM1', 'lpt9', 'COM¹']) assert.match(folderNameProblem(name) ?? '', /keeps the name/, name);
  assert.ok(folderNameProblem('x'.repeat(256)));
});

test('what alc new refuses at the path: a file, or a folder that is not empty', () => {
  assert.equal(targetProblem('clock', 'none'), undefined);
  assert.equal(targetProblem('clock', 'empty-folder'), undefined);
  assert.equal(targetProblem('clock', 'folder'), 'clock is there already, and not empty.');
  assert.match(targetProblem('clock', 'file') ?? '', /a file named clock/);
});

test('the name offered is one not taken', () => {
  assert.equal(suggestedName('clock', () => false), 'my-clock');
  const taken = new Set(['my-clock', 'my-clock-2']);
  assert.equal(suggestedName('clock', (n) => taken.has(n)), 'my-clock-3');
});
