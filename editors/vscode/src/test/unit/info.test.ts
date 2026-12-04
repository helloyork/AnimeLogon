// The status bar's words from alc info --json.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { parseInfo, readsNoPlugins, statusDisplay, statusOf } from '../../info';

function info(installed: boolean, parser: object, ok: boolean): string {
  return JSON.stringify({
    alc: '0.1.0',
    arch: 'x64',
    protocol: { oldest: 1, newest: 1 },
    animelogon: { installed, folder: installed ? 'C:\\Program Files\\AnimeLogon' : '', version: installed ? '1.1.0' : '' },
    parser: { path: '', from: '', animelogon: '', oldest: 0, newest: 0, protocol: 0, problem: '', ...parser },
    webview2: { version: '' },
    project: { root: 'D:\\w', kind: 'none' },
    ok,
  });
}

test('AnimeLogon and its version when alc can use its parser', () => {
  const s = statusOf(parseInfo(info(true, { path: 'C:\\Program Files\\AnimeLogon\\parser.exe', from: 'AnimeLogon', animelogon: '1.1.0', protocol: 1 }, true)));
  assert.equal(s.state, 'ok');
  assert.equal(s.text, 'AnimeLogon 1.1.0');
  assert.match(s.tooltip, /alc 0\.1\.0 checks with C:\\Program Files\\AnimeLogon\\parser\.exe\./);
});

test('a parser named by ALC_PARSER says so', () => {
  const s = statusOf(parseInfo(info(false, { path: 'D:\\b\\parser.exe', from: 'ALC_PARSER', animelogon: '1.2.0', protocol: 1 }, true)));
  assert.equal(s.text, 'AnimeLogon 1.2.0');
  assert.match(s.tooltip, /\(from ALC_PARSER\)/);
});

test('not installed', () => {
  const s = statusOf(parseInfo(info(false, { problem: 'AnimeLogon is not installed. Get it from …' }, false)));
  assert.equal(s.state, 'not-installed');
  assert.equal(s.text, 'AnimeLogon not installed');
  assert.match(s.tooltip, /^AnimeLogon is not installed/);
});

test('installed but unusable: no parser, too old, alc too old, a parser that is not there', () => {
  const noParser = statusOf(parseInfo(info(true, { from: 'AnimeLogon', problem: 'AnimeLogon 1.0.0 has no parser; alc needs AnimeLogon 1.1 or later.' }, false)));
  assert.equal(noParser.state, 'unusable');
  assert.equal(noParser.text, 'AnimeLogon 1.1.0 has no parser');
  const old = statusOf(parseInfo(info(true, { path: 'p', from: 'AnimeLogon', animelogon: '1.1.0', problem: 'AnimeLogon 1.1.0 is too old for this alc. Update AnimeLogon, or install an older alc.' }, false)));
  assert.equal(old.text, 'AnimeLogon 1.1.0 too old');
  const alcOld = statusOf(parseInfo(info(true, { path: 'p', from: 'AnimeLogon', problem: 'This alc is too old for AnimeLogon 1.3.0. Update it.' }, false)));
  assert.equal(alcOld.text, 'alc too old');
  const missing = statusOf(parseInfo(info(false, { path: 'D:\\nope\\parser.exe', from: 'ALC_PARSER', problem: 'D:\\nope\\parser.exe (from ALC_PARSER) is not there.' }, false)));
  assert.equal(missing.state, 'unusable');
  assert.equal(missing.text, 'AnimeLogon: no parser');
  assert.match(missing.tooltip, /is not there/);
});

test('no alc at all', () => {
  const s = statusOf(undefined, 'D:\\x\\alc.exe is not there');
  assert.equal(s.state, 'no-alc');
  assert.equal(s.text, 'alc not installed');
  assert.equal(s.tooltip, 'D:\\x\\alc.exe is not there\nSelect to install alc.');
  assert.equal(parseInfo('not json'), undefined);
});

const ok = statusOf(parseInfo(info(true, { path: 'C:\\Program Files\\AnimeLogon\\parser.exe', from: 'AnimeLogon', animelogon: '1.1.0', protocol: 1 }, true)));

test('the status bar names the active project by its kind icon and its name, beside AnimeLogon', () => {
  const s = statusDisplay(ok, { kind: 'component', name: 'clock', root: 'D:\\w\\clock' });
  assert.equal(s.text, '$(layout) clock · AnimeLogon 1.1.0');
  assert.match(s.tooltip, /^Component clock: D:\\w\\clock\n/);
  assert.equal(statusDisplay(ok, { kind: 'theme', name: 'evening', root: 'D:\\w\\evening' }).text, '$(symbol-color) evening · AnimeLogon 1.1.0');
  assert.equal(statusDisplay(ok, { kind: 'plugin', name: 'harbour', root: 'D:\\w\\harbour' }).text, '$(plug) harbour · AnimeLogon 1.1.0');
});

test('without a project (another .alc file), AnimeLogon alone, as before', () => {
  assert.equal(statusDisplay(ok).text, '$(check) AnimeLogon 1.1.0');
  assert.equal(statusDisplay(statusOf(undefined, 'no alc')).text, '$(warning) alc not installed');
});

test('a warning takes the kind icon when alc cannot work', () => {
  const s = statusDisplay(statusOf(undefined, 'no alc'), { kind: 'component', name: 'clock', root: 'D:\\w\\clock' });
  assert.equal(s.text, '$(warning) clock · alc not installed');
});

test('a plugin, when the parser reads no plugins: said there, and only for plugins', () => {
  const words = 'The parser of AnimeLogon 1.1.0 reads no plugins: update AnimeLogon to check and pack them.';
  const s = statusDisplay(ok, { kind: 'plugin', name: 'harbour', root: 'D:\\w\\harbour' }, words);
  assert.equal(s.text, '$(warning) harbour · AnimeLogon 1.1.0 reads no plugins');
  assert.ok(s.tooltip.includes(words));
  assert.equal(statusDisplay(ok, { kind: 'component', name: 'clock', root: 'D:\\w\\clock' }, words).text, '$(layout) clock · AnimeLogon 1.1.0');
});

test("alc's refusal of a plugin by a parser that reads none: exit 3 and its words", () => {
  const words = 'The parser of AnimeLogon 1.1.0 reads no plugins: update AnimeLogon to check and pack them.\r\n';
  assert.equal(readsNoPlugins(3, words), true);
  assert.equal(readsNoPlugins(1, words), false);
  assert.equal(readsNoPlugins(3, 'AnimeLogon is not installed'), false);
});
