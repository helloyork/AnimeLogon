// What alc check --json and alc pack --json print, turned into problems on files.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { countProblems, packReport, parseCheck, parsePack, problemsByFile, resultSummary } from '../../report';

const root = 'D:\\work\\clock';
const files = new Set(['D:\\work\\clock\\component.alc', 'D:\\work\\clock\\lib\\time.lua', 'D:\\work\\clock\\feed.alc']);
const isFile = (p: string) => files.has(p);

function check(diagnostics: object[], kind = 'component'): string {
  return JSON.stringify({ ok: false, items: [{ path: root, kind, format: 2, ok: false, diagnostics, summary: null }] });
}

test('the report is read from the line of JSON alc prints, whatever else is printed', () => {
  const out = `something first\r\n${check([])}\r\n`;
  const report = parseCheck(out);
  assert.ok(report);
  assert.equal(report.items.length, 1);
  assert.equal(parseCheck(''), undefined);
  assert.equal(parseCheck('AnimeLogon is not installed.'), undefined);
  assert.equal(parseCheck('{"not":"a report"}'), undefined);
  assert.equal(parseCheck('{broken'), undefined);
});

test('a problem on component.alc goes on its line, counted from 0', () => {
  const report = parseCheck(check([{ severity: 'error', file: 'component.alc', line: 12, column: null, message: "<span> takes no attribute 'fade'", code: null }]))!;
  const byFile = problemsByFile(report, { root, mainFile: 'component.alc', isFile });
  assert.deepEqual([...byFile.keys()], ['D:\\work\\clock\\component.alc']);
  assert.deepEqual(byFile.get('D:\\work\\clock\\component.alc'), [
    { line: 11, severity: 'error', message: "<span> takes no attribute 'fade'", code: undefined },
  ]);
});

test('a problem in a module or an imported file goes on that file', () => {
  const report = parseCheck(
    check([
      { severity: 'error', file: 'lib/time.lua', line: 3, message: 'unexpected symbol' },
      { severity: 'warning', file: 'feed.alc', line: 1, message: 'a warning' },
    ]),
  )!;
  const byFile = problemsByFile(report, { root, mainFile: 'component.alc', isFile });
  assert.equal(byFile.get('D:\\work\\clock\\lib\\time.lua')?.[0].line, 2);
  assert.equal(byFile.get('D:\\work\\clock\\feed.alc')?.[0].severity, 'warning');
});

test('severities map to error, warning and information', () => {
  const report = parseCheck(
    check([
      { severity: 'error', file: null, line: null, message: 'e' },
      { severity: 'warning', file: null, line: null, message: 'w' },
      { severity: 'note', file: null, line: null, message: 'n' },
      { severity: 'something new', file: null, line: null, message: 'x' },
    ]),
  )!;
  const list = problemsByFile(report, { root, mainFile: 'component.alc', isFile }).get('D:\\work\\clock\\component.alc')!;
  assert.deepEqual(
    list.map((p) => p.severity),
    ['error', 'warning', 'information', 'information'],
  );
  assert.equal(countProblems(report), '1 error, 1 warning, 2 notes');
});

test('a problem that names no file goes on the project file, on its line when it has one', () => {
  const report = parseCheck(
    check([
      { severity: 'error', file: null, line: null, message: 'there is no such file or folder' },
      { severity: 'error', file: null, line: 7, message: 'on line 7' },
    ]),
  )!;
  const list = problemsByFile(report, { root, mainFile: 'component.alc', isFile }).get('D:\\work\\clock\\component.alc')!;
  assert.deepEqual(
    list.map((p) => [p.line, p.message]),
    [
      [0, 'there is no such file or folder'],
      [6, 'on line 7'],
    ],
  );
});

test('a theme package: theme.xml is the project file, and what is not a file on disk is named on its first line', () => {
  const themeRoot = 'D:\\work\\evening';
  const themeFiles = new Set(['D:\\work\\evening\\theme.xml', 'D:\\work\\evening\\components\\weekday.xml', 'D:\\work\\evening\\components\\a.alcomp']);
  const report = parseCheck(
    JSON.stringify({
      ok: false,
      items: [
        {
          path: themeRoot,
          kind: 'theme',
          format: 1,
          ok: false,
          diagnostics: [
            { severity: 'error', file: 'components/a.alcomp/component.alc', line: 4, message: 'line four is wrong' },
            { severity: 'error', file: 'components/weekday.xml', line: 2, message: 'bad element' },
            { severity: 'error', file: 'extra\\', line: null, message: 'extra\\ is not part of a theme package' },
            { severity: 'error', file: 'theme.xml', line: 9, message: 'theme.xml names x, which is missing' },
          ],
          summary: null,
        },
      ],
    }),
  )!;
  const byFile = problemsByFile(report, { root: themeRoot, mainFile: 'theme.xml', isFile: (p) => themeFiles.has(p) });
  assert.deepEqual(byFile.get('D:\\work\\evening\\components\\weekday.xml'), [{ line: 1, severity: 'error', message: 'bad element', code: undefined }]);
  assert.deepEqual(
    byFile.get('D:\\work\\evening\\theme.xml')!.map((p) => [p.line, p.message]),
    [
      [0, 'components/a.alcomp/component.alc:4: line four is wrong'],
      [0, 'extra\\ is not part of a theme package'],
      [8, 'theme.xml names x, which is missing'],
    ],
  );
});

test('a file outside the project is never marked', () => {
  const report = parseCheck(check([{ severity: 'error', file: '..\\other\\component.alc', line: 2, message: 'elsewhere' }]))!;
  const byFile = problemsByFile(report, { root, mainFile: 'component.alc', isFile: () => true });
  assert.deepEqual([...byFile.keys()], ['D:\\work\\clock\\component.alc']);
  assert.equal(byFile.get('D:\\work\\clock\\component.alc')![0].message, '..\\other\\component.alc:2: elsewhere');
});

test('a report without problems marks no file', () => {
  const report = parseCheck(JSON.stringify({ ok: true, items: [{ path: root, kind: 'component', format: 2, ok: true, diagnostics: [], summary: 'fine' }] }))!;
  assert.equal(problemsByFile(report, { root, mainFile: 'component.alc', isFile }).size, 0);
  assert.equal(countProblems(report), 'no problems');
});

test("alc pack's output gives the package and the problems", () => {
  const ok = parsePack(JSON.stringify({ ok: true, out: 'D:\\work\\clock\\.alc\\build\\clock.alcomp', item: { path: root, kind: 'component', format: 2, ok: true, diagnostics: [], summary: 's' } }))!;
  assert.equal(ok.out, 'D:\\work\\clock\\.alc\\build\\clock.alcomp');
  assert.equal(packReport(ok).items.length, 1);
  const refused = parsePack(JSON.stringify({ ok: false, out: null, item: { kind: 'component', diagnostics: [{ severity: 'error', file: 'component.alc', line: 1, message: 'm' }] } }))!;
  assert.equal(refused.out, null);
  assert.equal(problemsByFile(packReport(refused), { root, mainFile: 'component.alc', isFile }).get('D:\\work\\clock\\component.alc')![0].line, 0);
  assert.equal(parsePack(check([])), undefined);
});

test("a check's result for the Projects view: accepted, with warnings, or what it refused for", () => {
  assert.equal(resultSummary({ ok: true, items: [{ kind: 'component', diagnostics: [] }] }), 'accepted');
  assert.equal(resultSummary({ ok: true, items: [{ kind: 'component', diagnostics: [{ severity: 'warning', message: 'w' }] }] }), 'accepted, 1 warning');
  assert.equal(
    resultSummary({ ok: false, items: [{ kind: 'plugin', diagnostics: [{ severity: 'error', message: 'a' }, { severity: 'error', message: 'b' }] }] }),
    '2 errors',
  );
  assert.equal(resultSummary({ ok: false, items: [] }), 'refused');
});

test("a plugin's problem without a file goes on plugin.xml, and one on its theme's file on that file", () => {
  const report = {
    ok: false,
    items: [
      {
        path: '.',
        kind: 'plugin',
        diagnostics: [
          { severity: 'error', file: null, line: null, message: 'no files' },
          { severity: 'error', file: 'theme/theme.xml', line: null, message: 'installing the plugin would leave out the theme' },
        ],
      },
    ],
  };
  const files = new Set(['D:\\w\\harbour\\theme\\theme.xml']);
  const byFile = problemsByFile(report, { root: 'D:\\w\\harbour', mainFile: 'plugin.xml', isFile: (p) => files.has(p) });
  assert.deepEqual([...byFile.keys()], ['D:\\w\\harbour\\plugin.xml', 'D:\\w\\harbour\\theme\\theme.xml']);
});
