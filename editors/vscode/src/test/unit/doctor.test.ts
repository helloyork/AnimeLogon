// The status bar's words from alc doctor --json.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { parseDoctor, statusOf } from '../../doctor';

function doctor(installed: boolean, parser: object, ok: boolean): string {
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
  const s = statusOf(parseDoctor(doctor(true, { path: 'C:\\Program Files\\AnimeLogon\\parser.exe', from: 'AnimeLogon', animelogon: '1.1.0', protocol: 1 }, true)));
  assert.equal(s.state, 'ok');
  assert.equal(s.text, 'AnimeLogon 1.1.0');
  assert.match(s.tooltip, /alc 0\.1\.0 checks with C:\\Program Files\\AnimeLogon\\parser\.exe\./);
});

test('a parser named by ALC_PARSER says so', () => {
  const s = statusOf(parseDoctor(doctor(false, { path: 'D:\\b\\parser.exe', from: 'ALC_PARSER', animelogon: '1.2.0', protocol: 1 }, true)));
  assert.equal(s.text, 'AnimeLogon 1.2.0');
  assert.match(s.tooltip, /\(from ALC_PARSER\)/);
});

test('not installed', () => {
  const s = statusOf(parseDoctor(doctor(false, { problem: 'AnimeLogon is not installed. Get it from …' }, false)));
  assert.equal(s.state, 'not-installed');
  assert.equal(s.text, 'AnimeLogon not installed');
  assert.match(s.tooltip, /^AnimeLogon is not installed/);
});

test('installed but unusable: no parser, too old, alc too old, a parser that is not there', () => {
  const noParser = statusOf(parseDoctor(doctor(true, { from: 'AnimeLogon', problem: 'AnimeLogon 1.0.0 has no parser; alc needs AnimeLogon 1.1 or later.' }, false)));
  assert.equal(noParser.state, 'unusable');
  assert.equal(noParser.text, 'AnimeLogon 1.1.0 has no parser');
  const old = statusOf(parseDoctor(doctor(true, { path: 'p', from: 'AnimeLogon', animelogon: '1.1.0', problem: 'AnimeLogon 1.1.0 is too old for this alc. Update AnimeLogon, or install an older alc.' }, false)));
  assert.equal(old.text, 'AnimeLogon 1.1.0 too old');
  const alcOld = statusOf(parseDoctor(doctor(true, { path: 'p', from: 'AnimeLogon', problem: 'This alc is too old for AnimeLogon 1.3.0. Update it.' }, false)));
  assert.equal(alcOld.text, 'alc too old');
  const missing = statusOf(parseDoctor(doctor(false, { path: 'D:\\nope\\parser.exe', from: 'ALC_PARSER', problem: 'D:\\nope\\parser.exe (from ALC_PARSER) is not there.' }, false)));
  assert.equal(missing.state, 'unusable');
  assert.equal(missing.text, 'AnimeLogon: no parser');
  assert.match(missing.tooltip, /is not there/);
});

test('no alc at all', () => {
  const s = statusOf(undefined, 'D:\\x\\alc.exe is not there');
  assert.equal(s.state, 'no-alc');
  assert.equal(s.text, 'alc not installed');
  assert.equal(s.tooltip, 'D:\\x\\alc.exe is not there\nSelect to install alc.');
  assert.equal(parseDoctor('not json'), undefined);
});
