// A plugin's <files> element written into its plugin.xml from alc files --json.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { FilesPlan, filesEdit, parseFiles, PluginFile } from '../../filesList';

const A = 'a'.repeat(64);
const B = 'b'.repeat(64);
const files: PluginFile[] = [
  { path: 'engine/x64/harbour.exe', bytes: 98304, sha256: A },
  { path: 'still.png', bytes: 140, sha256: B },
];

// The text after the plan's edit.
function apply(text: string, plan: FilesPlan): string {
  assert.ok('edit' in plan, `no edit: ${JSON.stringify(plan)}`);
  return text.slice(0, plan.edit.start) + plan.edit.text + text.slice(plan.edit.end);
}

test('what alc files --json prints', () => {
  const out = `{"ok":true,"error":null,"files":[{"path":"still.png","bytes":140,"sha256":"${B}"}],"xml":"  <files>\\n  </files>\\n"}\r\n`;
  assert.deepEqual(parseFiles(out), { ok: true, error: null, files: [{ path: 'still.png', bytes: 140, sha256: B }] });
  assert.deepEqual(parseFiles('{"ok":false,"error":"D:\\\\x is not a folder","files":[],"xml":null}'), { ok: false, error: 'D:\\x is not a folder', files: [] });
  assert.equal(parseFiles('The parser of AnimeLogon 1.1.0 reads no plugins'), undefined);
});

test('an existing <files> is replaced, in the file\'s CRLF line endings and two-space indentation', () => {
  const text = [
    '<?xml version="1.0" encoding="utf-8"?>',
    '<plugin id="7f3a9c21d4e85b60" version="1.0.0" contract="1">',
    '  <name lang="en" text="Harbour"/>',
    '  <files>',
    '    <file path="old.png" bytes="1" sha256="00"/>',
    '  </files>',
    '</plugin>',
    '',
  ].join('\r\n');
  const plan = filesEdit(text, files);
  assert.ok('edit' in plan && plan.replaced);
  assert.equal(
    apply(text, plan),
    [
      '<?xml version="1.0" encoding="utf-8"?>',
      '<plugin id="7f3a9c21d4e85b60" version="1.0.0" contract="1">',
      '  <name lang="en" text="Harbour"/>',
      '  <files>',
      `    <file path="engine/x64/harbour.exe" bytes="98304" sha256="${A}"/>`,
      `    <file path="still.png" bytes="140" sha256="${B}"/>`,
      '  </files>',
      '</plugin>',
      '',
    ].join('\r\n'),
  );
});

test('a missing <files> goes last in <plugin>, indented as its other children (tabs, LF)', () => {
  const text = '<plugin id="7f3a9c21d4e85b60" version="1" contract="1">\n\t<name lang="en" text="H"/>\n\t<engine arch="x64" exe="engine/x64/harbour.exe"/>\n</plugin>\n';
  const plan = filesEdit(text, files);
  assert.ok('edit' in plan && !plan.replaced);
  assert.equal(
    apply(text, plan),
    `<plugin id="7f3a9c21d4e85b60" version="1" contract="1">\n\t<name lang="en" text="H"/>\n\t<engine arch="x64" exe="engine/x64/harbour.exe"/>\n` +
      `\t<files>\n\t\t<file path="engine/x64/harbour.exe" bytes="98304" sha256="${A}"/>\n\t\t<file path="still.png" bytes="140" sha256="${B}"/>\n\t</files>\n</plugin>\n`,
  );
});

test('four-space indentation, kept for the element and its children', () => {
  const text = '<plugin contract="1">\r\n    <name lang="en" text="H"/>\r\n    <files/>\r\n</plugin>';
  const out = apply(text, filesEdit(text, files.slice(1)));
  assert.equal(out, `<plugin contract="1">\r\n    <name lang="en" text="H"/>\r\n    <files>\r\n        <file path="still.png" bytes="140" sha256="${B}"/>\r\n    </files>\r\n</plugin>`);
});

test('the existing children\'s own indentation is kept', () => {
  const text = '<plugin contract="1">\n  <files>\n      <file path="x" bytes="1" sha256="0"/>\n  </files>\n</plugin>\n';
  assert.equal(
    apply(text, filesEdit(text, files.slice(1))),
    `<plugin contract="1">\n  <files>\n      <file path="still.png" bytes="140" sha256="${B}"/>\n  </files>\n</plugin>\n`,
  );
});

test('</plugin> on the line of another element is moved to a line of its own', () => {
  const text = '<plugin contract="1">\n  <name lang="en" text="H"/></plugin>';
  assert.equal(
    apply(text, filesEdit(text, [])),
    '<plugin contract="1">\n  <name lang="en" text="H"/>\n  <files>\n  </files>\n</plugin>',
  );
});

test('a <files> in a comment, or deeper than <plugin>\'s children, is not the element', () => {
  const text = [
    '<?xml version="1.0"?>',
    '<!-- <plugin contract="1"><files></files></plugin> -->',
    '<plugin contract="1">',
    '  <settings><files id="f"/></settings>',
    '  <!-- <files> goes below -->',
    '</plugin>',
  ].join('\n');
  const plan = filesEdit(text, files.slice(1));
  assert.ok('edit' in plan && !plan.replaced);
  assert.match(apply(text, plan), /<!-- <files> goes below -->\n  <files>\n    <file path="still.png"[^\n]*\n  <\/files>\n<\/plugin>$/);
});

test('an element already listing the files as they would be written is left alone', () => {
  const text = `<plugin contract="1">\n  <files>\n    <file path="still.png" bytes="140" sha256="${B}"/>\n  </files>\n</plugin>\n`;
  assert.deepEqual(filesEdit(text, files.slice(1)), { unchanged: true });
});

test('attribute values are escaped, and quoted ">" inside tags are stepped over', () => {
  const text = '<plugin contract="1" note="a > b">\n  <name lang="en" text="x > y"/>\n</plugin>\n';
  const out = apply(text, filesEdit(text, [{ path: 'a&b"c.png', bytes: 3, sha256: B }]));
  assert.match(out, /<file path="a&amp;b&quot;c\.png" bytes="3"/);
  assert.match(out, /text="x > y"\/>\n  <files>/);
});

test('what cannot take the element is said', () => {
  assert.ok('problem' in filesEdit('<theme format="1"/>', files));
  assert.ok('problem' in filesEdit('', files));
  assert.ok('problem' in filesEdit('<plugin contract="1"/>', files));
  assert.ok('problem' in filesEdit('<plugin contract="1">\n  <name/>', files));
  assert.ok('problem' in filesEdit('<plugin contract="1">\n  <files>\n</plugin>', files));
});
