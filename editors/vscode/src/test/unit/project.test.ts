// Finding the project a file belongs to, as alc does.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { findProject, isAtOrInside, looksLikePlugin, ProjectFs, projectsFromFiles } from '../../project';

// A disk of folders and files; a file's content is its head.
function disk(entries: Record<string, string | null>): ProjectFs {
  const files = new Map<string, string>();
  const dirs = new Set<string>();
  for (const [p, content] of Object.entries(entries)) {
    if (content === null) dirs.add(p.toLowerCase());
    else files.set(p.toLowerCase(), content);
    // Every folder above an entry is there too.
    for (let d = p.slice(0, p.lastIndexOf('\\')); d.includes('\\'); d = d.slice(0, d.lastIndexOf('\\'))) dirs.add(d.toLowerCase());
  }
  return {
    exists: (p) => files.has(p.toLowerCase()) || dirs.has(p.toLowerCase()),
    isDirectory: (p) => dirs.has(p.toLowerCase()),
    head: (p) => files.get(p.toLowerCase()),
  };
}

test('a component: the nearest folder above with component.alc', () => {
  const fs = disk({ 'D:\\w\\clock\\component.alc': '<meta/>', 'D:\\w\\clock\\lib\\time.lua': '', 'D:\\w\\clock\\assets\\a.svg': '' });
  assert.deepEqual(findProject('D:\\w\\clock\\lib\\time.lua', fs), {
    root: 'D:\\w\\clock',
    kind: 'component',
    mainFile: 'D:\\w\\clock\\component.alc',
  });
  assert.equal(findProject('D:\\w\\clock\\component.alc', fs)?.root, 'D:\\w\\clock');
  assert.equal(findProject('D:\\w\\clock', fs)?.root, 'D:\\w\\clock');
  assert.equal(findProject('D:\\w\\clock\\assets', fs)?.root, 'D:\\w\\clock');
});

test('a theme package: the folder with an AnimeLogon theme.xml', () => {
  const fs = disk({ 'D:\\w\\evening\\theme.xml': '<?xml version="1.0"?>\n<theme format="1" name="Evening">', 'D:\\w\\evening\\components\\day.xml': '' });
  assert.deepEqual(findProject('D:\\w\\evening\\components\\day.xml', fs), {
    root: 'D:\\w\\evening',
    kind: 'theme',
    mainFile: 'D:\\w\\evening\\theme.xml',
  });
});

test("another program's theme.xml is no project, and the search stops there as alc's does", () => {
  const fs = disk({ 'D:\\w\\component.alc': '', 'D:\\w\\app\\theme.xml': '<resources><style name="x"/></resources>', 'D:\\w\\app\\x.xml': '' });
  assert.equal(findProject('D:\\w\\app\\x.xml', fs), undefined);
});

test('the search stops at a repository root and at the drive root', () => {
  const fs = disk({ 'D:\\component.alc': '', 'D:\\repo\\.git': null, 'D:\\repo\\src\\a.txt': '' });
  assert.equal(findProject('D:\\repo\\src\\a.txt', fs), undefined);
  assert.equal(findProject('E:\\nothing\\here.txt', disk({ 'E:\\nothing\\here.txt': '' })), undefined);
});

test('component.alc wins over theme.xml in the same folder, as in alc', () => {
  const fs = disk({ 'D:\\w\\both\\component.alc': '', 'D:\\w\\both\\theme.xml': '<theme format="1">' });
  assert.equal(findProject('D:\\w\\both\\component.alc', fs)?.kind, 'component');
});

const PLUGIN = '<?xml version="1.0" encoding="utf-8"?>\n<plugin id="7f3a9c21d4e85b60" version="1.0.0" contract="1">';
const THEME = '<theme format="1" name="Harbour">';

test('a plugin: the folder with an AnimeLogon plugin.xml, from any file in it', () => {
  const fs = disk({ 'D:\\w\\harbour\\plugin.xml': PLUGIN, 'D:\\w\\harbour\\engine\\x64\\harbour.exe': '' });
  assert.deepEqual(findProject('D:\\w\\harbour\\engine\\x64\\harbour.exe', fs), {
    root: 'D:\\w\\harbour',
    kind: 'plugin',
    mainFile: 'D:\\w\\harbour\\plugin.xml',
  });
  assert.equal(findProject('D:\\w\\harbour', fs)?.kind, 'plugin');
});

test("a plugin's theme folder belongs to the plugin, as in alc", () => {
  const fs = disk({
    'D:\\w\\harbour\\plugin.xml': PLUGIN,
    'D:\\w\\harbour\\theme\\theme.xml': THEME,
    'D:\\w\\harbour\\theme\\components\\day.xml': '',
  });
  for (const start of ['D:\\w\\harbour\\theme\\theme.xml', 'D:\\w\\harbour\\theme\\components\\day.xml', 'D:\\w\\harbour\\theme']) {
    const p = findProject(start, fs);
    assert.equal(p?.kind, 'plugin', start);
    assert.equal(p?.root, 'D:\\w\\harbour', start);
  }
});

test('a theme folder of another name, or without plugin.xml above it, is a theme package', () => {
  const fs = disk({
    'D:\\w\\harbour\\plugin.xml': PLUGIN,
    'D:\\w\\harbour\\look\\theme.xml': THEME,
    'D:\\w\\alone\\theme\\theme.xml': THEME,
  });
  assert.deepEqual(findProject('D:\\w\\harbour\\look\\theme.xml', fs), {
    root: 'D:\\w\\harbour\\look',
    kind: 'theme',
    mainFile: 'D:\\w\\harbour\\look\\theme.xml',
  });
  assert.equal(findProject('D:\\w\\alone\\theme\\theme.xml', fs)?.kind, 'theme');
});

test("Eclipse's and Cordova's plugin.xml are no plugin, and end the search", () => {
  const fs = disk({
    'D:\\w\\component.alc': '',
    'D:\\w\\eclipse\\plugin.xml': '<?xml version="1.0"?>\n<?eclipse version="3.4"?>\n<plugin>\n<extension point="x"/>',
    'D:\\w\\eclipse\\src\\a.java': '',
    'D:\\w\\cordova\\plugin.xml': '<plugin xmlns="http://apache.org/cordova/ns/plugins/1.0" id="p" version="1.0.0">',
  });
  assert.equal(findProject('D:\\w\\eclipse\\src\\a.java', fs), undefined);
  assert.equal(findProject('D:\\w\\cordova\\plugin.xml', fs), undefined);
});

test('the order alc keeps in one folder: component.alc, then theme.xml, then plugin.xml', () => {
  const fs = disk({ 'D:\\w\\a\\component.alc': '', 'D:\\w\\a\\plugin.xml': PLUGIN, 'D:\\w\\b\\theme.xml': THEME, 'D:\\w\\b\\plugin.xml': PLUGIN });
  assert.equal(findProject('D:\\w\\a', fs)?.kind, 'component');
  assert.equal(findProject('D:\\w\\b', fs)?.kind, 'theme');
});

test('a component inside a plugin folder is a project of its own: the nearest wins', () => {
  const fs = disk({ 'D:\\w\\harbour\\plugin.xml': PLUGIN, 'D:\\w\\harbour\\src\\badge\\component.alc': '' });
  assert.equal(findProject('D:\\w\\harbour\\src\\badge\\component.alc', fs)?.kind, 'component');
});

test('the projects a workspace search finds: each once, by the file it is known by', () => {
  const fs = disk({
    'D:\\w\\clock\\component.alc': '',
    'D:\\w\\clock\\theme.xml': THEME,
    'D:\\w\\evening\\theme.xml': THEME,
    'D:\\w\\harbour\\plugin.xml': PLUGIN,
    'D:\\w\\harbour\\theme\\theme.xml': THEME,
    'D:\\w\\android\\theme.xml': '<resources/>',
  });
  const found = projectsFromFiles(
    [
      'D:\\w\\clock\\component.alc',
      'D:\\w\\clock\\theme.xml',
      'D:\\w\\evening\\theme.xml',
      'D:\\w\\harbour\\theme\\theme.xml',
      'D:\\w\\harbour\\plugin.xml',
      'D:\\w\\android\\theme.xml',
    ],
    fs,
  );
  assert.deepEqual(
    found.map((p) => [p.root, p.kind]),
    [
      ['D:\\w\\clock', 'component'],
      ['D:\\w\\evening', 'theme'],
      ['D:\\w\\harbour', 'plugin'],
    ],
  );
});

test('isAtOrInside: the folder itself and what is under it, case aside', () => {
  assert.equal(isAtOrInside('D:\\w', 'd:\\W\\clock'), true);
  assert.equal(isAtOrInside('D:\\w\\clock', 'D:\\w\\clock'), true);
  assert.equal(isAtOrInside('D:\\w\\clock', 'D:\\w\\clock2'), false);
  assert.equal(isAtOrInside('D:\\w\\clock', 'D:\\w'), false);
  assert.equal(isAtOrInside('D:\\w', 'D:\\w\\..odd'), true);
  assert.equal(isAtOrInside('D:\\w', 'E:\\w'), false);
});

test('looksLikePlugin wants the contract attribute the format requires', () => {
  assert.equal(looksLikePlugin(PLUGIN), true);
  assert.equal(looksLikePlugin('<plugin\n  contract="1"\n  id="x">'), true);
  assert.equal(looksLikePlugin('<plugin id="x">'), false);
  assert.equal(looksLikePlugin(undefined), false);
});
