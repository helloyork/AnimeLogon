// Choosing the project a command acts on, and naming the workspace's projects in lists.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Project } from '../../project';
import { chooseProject, describeKinds, groupByFolder, parentChoices, pickItems, relativePlace } from '../../projectList';

const clock: Project = { root: 'D:\\w\\components\\clock', kind: 'component', mainFile: 'D:\\w\\components\\clock\\component.alc' };
const todo: Project = { root: 'D:\\w\\components\\todo', kind: 'component', mainFile: 'D:\\w\\components\\todo\\component.alc' };
const evening: Project = { root: 'D:\\w\\evening', kind: 'theme', mainFile: 'D:\\w\\evening\\theme.xml' };
const harbour: Project = { root: 'E:\\shared\\harbour', kind: 'plugin', mainFile: 'E:\\shared\\harbour\\plugin.xml' };

test("the active editor's project when the command works on its kind", () => {
  assert.deepEqual(chooseProject(['component'], clock, [clock, todo]), { project: clock });
  assert.deepEqual(chooseProject(['component', 'theme', 'plugin'], evening, [clock, evening]), { project: evening });
});

test("else the workspace's only project of a fitting kind", () => {
  assert.deepEqual(chooseProject(['component'], undefined, [clock, evening, harbour]), { project: clock });
  // A theme package in front, and Preview run: the one component.
  assert.deepEqual(chooseProject(['component'], evening, [clock, evening]), { project: clock });
  assert.deepEqual(chooseProject(['plugin'], clock, [clock, harbour]), { project: harbour });
});

test('else a choice among the fitting projects only', () => {
  assert.deepEqual(chooseProject(['component'], undefined, [clock, evening, todo]), { pick: [clock, todo] });
  assert.deepEqual(chooseProject(['component', 'theme'], harbour, [clock, evening, harbour]), { pick: [clock, evening] });
});

test('none: said with the project in front when it is of another kind', () => {
  assert.deepEqual(chooseProject(['component'], undefined, []), { none: true });
  assert.deepEqual(chooseProject(['component'], evening, [evening]), { none: true, wrongKind: evening });
  assert.deepEqual(chooseProject(['plugin'], undefined, [clock, evening]), { none: true });
});

test('what a command works on, in words', () => {
  assert.equal(describeKinds(['component']), 'a component (a folder with component.alc)');
  assert.equal(describeKinds(['plugin']), 'a plugin (a folder with plugin.xml)');
  assert.equal(describeKinds(['component', 'theme']), 'a component or a theme package');
  assert.equal(describeKinds(['component', 'theme', 'plugin']), 'a component, a theme package or a plugin');
});

const one = [{ name: 'w', path: 'D:\\w' }];
const two = [
  { name: 'w', path: 'D:\\w' },
  { name: 'shared', path: 'E:\\shared' },
];

test("a project's place: relative to its workspace folder, with the folder's name when there are several", () => {
  assert.equal(relativePlace(clock.root, one), 'components\\clock');
  assert.equal(relativePlace('D:\\w', one), '.');
  assert.equal(relativePlace(harbour.root, one), 'E:\\shared\\harbour');
  assert.equal(relativePlace(harbour.root, two), 'shared: harbour');
  // Nested workspace folders: the innermost.
  assert.equal(relativePlace(clock.root, [...one, { name: 'components', path: 'D:\\w\\components' }]), 'components: clock');
});

test('the quick pick: name, kind and place, in the order of their places', () => {
  assert.deepEqual(
    pickItems([evening, todo, clock], one).map((i) => [i.label, i.description, i.detail]),
    [
      ['clock', 'component', 'components\\clock'],
      ['todo', 'component', 'components\\todo'],
      ['evening', 'theme package', 'evening'],
    ],
  );
});

test('the view groups projects by workspace folder, in the folders order, leaving out empty folders', () => {
  const groups = groupByFolder([harbour, evening, clock], [...two, { name: 'empty', path: 'F:\\empty' }]);
  assert.deepEqual(
    groups.map((g) => [g.folder?.name, g.projects.map((p) => p.root)]),
    [
      ['w', [clock.root, evening.root]],
      ['shared', [harbour.root]],
    ],
  );
  const outside = groupByFolder([harbour], one);
  assert.equal(outside.length, 1);
  assert.equal(outside[0].folder, undefined);
});

test("New Project's folders: the active project's folder, the workspace folders, then folders holding projects", () => {
  assert.deepEqual(parentChoices(clock, two, [clock, todo, evening, harbour]), ['D:\\w\\components', 'D:\\w', 'E:\\shared']);
  assert.deepEqual(parentChoices(undefined, [], []), []);
  assert.equal(parentChoices(undefined, two, [clock], 1).length, 1);
});
