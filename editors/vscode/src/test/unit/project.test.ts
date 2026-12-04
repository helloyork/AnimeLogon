// Finding the project a file belongs to, as alc does.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { findProject, ProjectFs } from '../../project';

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
