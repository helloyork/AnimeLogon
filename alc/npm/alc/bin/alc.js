#!/usr/bin/env node
// Runs alc.exe from the package npm installed for this Node's architecture beside this one
// (@animelogon/alc-win32-x64 or -arm64), with the same arguments and exit code. An x64 Node on an
// ARM64 computer runs the x64 alc, emulated; the parser it hands its work to runs natively.
'use strict';

const { spawn } = require('child_process');

if (process.platform !== 'win32') {
  console.error('alc runs on Windows, where AnimeLogon is.');
  process.exit(3);
}

const name = `@animelogon/alc-win32-${process.arch}`;
let exe;
try {
  exe = require.resolve(`${name}/alc.exe`);
} catch {
  console.error(`${name} is not installed. Install alc again with npm i -g @animelogon/alc, without --no-optional.`);
  process.exit(3);
}

const child = spawn(exe, process.argv.slice(2), { stdio: 'inherit', windowsHide: false });
// Ctrl+C reaches alc itself, which ends what it runs (alc dev closes its window); this waits for it.
process.on('SIGINT', () => {});
child.on('error', (e) => {
  console.error(e.message);
  process.exit(3);
});
child.on('exit', (code) => process.exit(code ?? 1));
