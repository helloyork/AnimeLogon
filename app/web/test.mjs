// Runs the page's unit tests: each test/*.test.mjs, bundled by esbuild with what it imports from
// src/ (TypeScript) into a folder of its own, then run by Node's test runner. npm run check runs it.
//   node test.mjs
import { build } from 'esbuild';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const tests = readdirSync(join(here, 'test')).filter(f => f.endsWith('.test.mjs')).sort();
const out = mkdtempSync(join(tmpdir(), 'animelogon-page-tests-'));
try {
  await build({
    entryPoints: tests.map(f => join(here, 'test', f)),
    bundle: true,
    platform: 'node',
    format: 'esm',
    outdir: out,
    outExtension: { '.js': '.mjs' },
    // A table the native tests hold the renderer to as well, as its text.
    loader: { '.h': 'text' },
    logLevel: 'warning',
  });
  const run = spawnSync(process.execPath, ['--test', ...tests.map(f => join(out, f))], { stdio: 'inherit' });
  process.exitCode = run.status ?? 1;
} finally {
  rmSync(out, { recursive: true, force: true });
}
