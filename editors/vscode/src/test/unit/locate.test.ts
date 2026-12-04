// Which alc is run, and the command line it is run with.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { commandLine, invocation, locateAlc, LocateOptions, quoteArgument } from '../../locate';

function options(files: string[], more: Partial<LocateOptions> = {}): LocateOptions {
  const set = new Set(files.map((f) => f.toLowerCase()));
  return {
    setting: '',
    projectRoot: 'D:\\w\\repo\\components\\clock',
    trusted: true,
    extensionDir: 'C:\\Users\\a\\.vscode\\extensions\\animelogon.animelogon-components-0.1.0-win32-x64',
    arch: 'x64',
    pathVariable: 'C:\\Windows\\System32;C:\\Users\\a\\AppData\\Roaming\\npm',
    isFile: (p) => set.has(p.toLowerCase()),
    ...more,
  };
}

const bundled = 'C:\\Users\\a\\.vscode\\extensions\\animelogon.animelogon-components-0.1.0-win32-x64\\bin\\alc.exe';
const shim = 'D:\\w\\repo\\node_modules\\.bin\\alc.cmd';
const x64 = 'D:\\w\\repo\\node_modules\\@animelogon\\alc-win32-x64\\alc.exe';
const arm64 = 'D:\\w\\repo\\node_modules\\@animelogon\\alc-win32-arm64\\alc.exe';
const globalShim = 'C:\\Users\\a\\AppData\\Roaming\\npm\\alc.cmd';

test('the setting comes first, quotes taken off', () => {
  assert.deepEqual(locateAlc(options([bundled, shim], { setting: ' "D:\\tools\\alc.exe" ' })), { path: 'D:\\tools\\alc.exe', from: 'setting' });
});

test("the project's npm alc: its alc.exe run directly, or alc.cmd when that is missing", () => {
  assert.deepEqual(locateAlc(options([bundled, shim, x64])), { path: x64, from: 'project' });
  assert.deepEqual(locateAlc(options([bundled, shim])), { path: shim, from: 'project' });
  // On ARM64 the native one, or the x64 one emulated.
  assert.deepEqual(locateAlc(options([shim, x64, arm64], { arch: 'arm64' })), { path: arm64, from: 'project' });
  assert.deepEqual(locateAlc(options([shim, x64], { arch: 'arm64' })), { path: x64, from: 'project' });
});

test("an untrusted workspace's node_modules is never run", () => {
  assert.deepEqual(locateAlc(options([bundled, shim, x64], { trusted: false })), { path: bundled, from: 'extension' });
});

test('then the alc that came with the extension, then the PATH', () => {
  assert.deepEqual(locateAlc(options([bundled])), { path: bundled, from: 'extension' });
  assert.deepEqual(locateAlc(options([globalShim])), { path: globalShim, from: 'PATH' });
  assert.deepEqual(locateAlc(options(['C:\\Windows\\System32\\alc.exe', globalShim])), { path: 'C:\\Windows\\System32\\alc.exe', from: 'PATH' });
  assert.equal(locateAlc(options([])), undefined);
  assert.equal(locateAlc(options([], { projectRoot: undefined, pathVariable: '' })), undefined);
});

test('arguments are quoted as Windows programs split them', () => {
  assert.equal(quoteArgument('check'), 'check');
  assert.equal(quoteArgument(''), '""');
  assert.equal(quoteArgument('D:\\My Components\\clock'), '"D:\\My Components\\clock"');
  assert.equal(quoteArgument('D:\\My Components\\'), '"D:\\My Components\\\\"');
  assert.equal(quoteArgument('say "hi"'), '"say \\"hi\\""');
  assert.equal(quoteArgument('a\\"b'), '"a\\\\\\"b"');
});

test('a program is run directly, its arguments as they are', () => {
  const i = invocation('D:\\tools\\alc.exe', ['check', '--json', 'D:\\a b']);
  assert.deepEqual(i, { file: 'D:\\tools\\alc.exe', args: ['check', '--json', 'D:\\a b'], verbatim: false });
  assert.equal(commandLine(i), 'D:\\tools\\alc.exe check --json "D:\\a b"');
});

test("a batch file is run by cmd, every character cmd treats specially escaped (twice, for npm's %*)", () => {
  const i = invocation('C:\\Users\\A B\\npm\\alc.cmd', ['check', 'D:\\x&y (1)\\100%'], 'C:\\Windows\\system32\\cmd.exe');
  assert.equal(i.file, 'C:\\Windows\\system32\\cmd.exe');
  assert.equal(i.verbatim, true);
  assert.deepEqual(i.args.slice(0, 3), ['/d', '/s', '/c']);
  assert.equal(
    i.args[3],
    '"C:\\Users\\A^ B\\npm\\alc.cmd ^^^"check^^^" ^^^"D:\\x^^^&y^^^ ^^^(1^^^)\\100^^^%^^^""',
  );
});
