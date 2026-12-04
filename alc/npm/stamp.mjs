// Gives the three npm packages alc's version, the main one requiring exactly that version of each
// platform package, and copies the built alc.exe files into the platform packages.
// usage: node alc/npm/stamp.mjs <version> <alc-x64.exe> <alc-arm64.exe>
import { copyFileSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const [version, x64, arm64] = process.argv.slice(2);
if (!/^\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?$/.test(version || '') || !x64 || !arm64) {
  console.error('usage: node alc/npm/stamp.mjs <version> <alc-x64.exe> <alc-arm64.exe>');
  process.exit(2);
}
const here = dirname(fileURLToPath(import.meta.url));
const stamp = (folder, change) => {
  const file = join(here, folder, 'package.json');
  const pkg = JSON.parse(readFileSync(file, 'utf8'));
  pkg.version = version;
  change?.(pkg);
  writeFileSync(file, JSON.stringify(pkg, null, 2) + '\n');
};
stamp('alc-win32-x64');
stamp('alc-win32-arm64');
stamp('alc', (pkg) => {
  for (const name of Object.keys(pkg.optionalDependencies)) pkg.optionalDependencies[name] = version;
});
copyFileSync(x64, join(here, 'alc-win32-x64', 'alc.exe'));
copyFileSync(arm64, join(here, 'alc-win32-arm64', 'alc.exe'));
console.log(`the npm packages are alc ${version}`);
