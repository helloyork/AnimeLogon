// Which alc is run, the mirror, and the command that installs alc.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import {
  commandLine,
  installCommand,
  installedAlc,
  locateAlc,
  LocateOptions,
  OFFICIAL_BASE,
  powerShellArguments,
  powerShellString,
  quoteArgument,
  readMirror,
} from '../../locate';

const localAppData = 'C:\\Users\\a\\AppData\\Local';
const installed = 'C:\\Users\\a\\AppData\\Local\\Programs\\alc\\alc.exe';
const onPath = 'D:\\tools\\alc.exe';

function options(files: string[], more: Partial<LocateOptions> = {}): LocateOptions {
  const set = new Set(files.map((f) => f.toLowerCase()));
  return {
    setting: '',
    localAppData,
    pathVariable: 'C:\\Windows\\System32;"D:\\tools";;C:\\Users\\a\\AppData\\Roaming\\npm',
    isFile: (p) => set.has(p.toLowerCase()),
    ...more,
  };
}

test('the setting comes first, quotes taken off', () => {
  assert.deepEqual(locateAlc(options([installed, onPath], { setting: ' "E:\\my alc\\alc.exe" ' })), { path: 'E:\\my alc\\alc.exe', from: 'setting' });
});

test('then the alc the install script put in %LOCALAPPDATA%\\Programs\\alc', () => {
  assert.equal(installedAlc(localAppData), installed);
  assert.equal(installedAlc(''), undefined);
  assert.deepEqual(locateAlc(options([installed, onPath])), { path: installed, from: 'installed' });
});

test('then alc.exe on the PATH; nothing else is run', () => {
  assert.deepEqual(locateAlc(options([onPath])), { path: onPath, from: 'PATH' });
  // Only alc.exe: a batch file of that name on the PATH or in a project is never run.
  assert.equal(locateAlc(options(['C:\\Users\\a\\AppData\\Roaming\\npm\\alc.cmd', 'D:\\w\\node_modules\\.bin\\alc.cmd'])), undefined);
  assert.equal(locateAlc(options([installed], { localAppData: '' })), undefined);
  assert.equal(locateAlc(options([], { pathVariable: '' })), undefined);
});

test('arguments are quoted as Windows programs split them', () => {
  assert.equal(quoteArgument('check'), 'check');
  assert.equal(quoteArgument(''), '""');
  assert.equal(quoteArgument('D:\\My Components\\clock'), '"D:\\My Components\\clock"');
  assert.equal(quoteArgument('D:\\My Components\\'), '"D:\\My Components\\\\"');
  assert.equal(quoteArgument('say "hi"'), '"say \\"hi\\""');
  assert.equal(commandLine('C:\\a b\\alc.exe', ['check', '--json', 'D:\\x y']), '"C:\\a b\\alc.exe" check --json "D:\\x y"');
});

test('a mirror is an https:// base URL, written without its closing slash', () => {
  assert.deepEqual(readMirror(''), {});
  assert.deepEqual(readMirror('   '), {});
  assert.deepEqual(readMirror('https://mirror.example.com/alc/'), { url: 'https://mirror.example.com/alc' });
  assert.deepEqual(readMirror(' https://mirror.example.com '), { url: 'https://mirror.example.com' });
  assert.deepEqual(readMirror("https://m.example.com/it's"), { url: "https://m.example.com/it's" });
  assert.match(readMirror('http://mirror.example.com/alc').problem!, /must be an https:\/\/ URL/);
  assert.match(readMirror('file:///C:/alc').problem!, /must be an https:\/\/ URL/);
  assert.match(readMirror('mirror.example.com/alc').problem!, /is not a URL/);
  assert.match(readMirror('https://m.example.com/alc?x=1').problem!, /base URL/);
  assert.match(readMirror('https://m.example.com/alc#x').problem!, /base URL/);
});

test('PowerShell single-quoted strings double every kind of single quote', () => {
  assert.equal(powerShellString('plain'), "'plain'");
  assert.equal(powerShellString("it's"), "'it''s'");
  assert.equal(powerShellString('a\u2019b\u2018c\u201Ad\u201Be'), "'a\u2019\u2019b\u2018\u2018c\u201A\u201Ad\u201B\u201Be'");
  assert.equal(powerShellString('$env:X `n "q"'), "'$env:X `n \"q\"'");
});

test('the install command: GitHub without a mirror, the mirror alone with one', () => {
  assert.equal(installCommand(), `irm ${OFFICIAL_BASE}/install.ps1 | iex`);
  assert.equal(installCommand(), 'irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex');
  assert.equal(
    installCommand('https://mirror.example.com/alc'),
    "$env:ALC_MIRROR = 'https://mirror.example.com/alc'; irm 'https://mirror.example.com/alc/install.ps1' | iex",
  );
  assert.equal(
    installCommand(readMirror("https://m.example.com/it's/").url),
    "$env:ALC_MIRROR = 'https://m.example.com/it''s'; irm 'https://m.example.com/it''s/install.ps1' | iex",
  );
});

test("powershell.exe's arguments: the command as one argument, the terminal left at a prompt", () => {
  assert.equal(
    powerShellArguments("$env:ALC_MIRROR = 'https://m.example.com'; irm 'https://m.example.com/install.ps1' | iex"),
    "-NoProfile -NoExit -Command \"$env:ALC_MIRROR = 'https://m.example.com'; irm 'https://m.example.com/install.ps1' | iex\"",
  );
});
