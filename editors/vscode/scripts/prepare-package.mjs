// Puts beside package.json what a VSIX carries but the repository keeps once, at its root: the
// licence (LICENSE) and the icon (icon.png, the 128-pixel picture in res/animelogon.ico, whose
// pictures are PNG files). vsce runs this before it packs (the vscode:prepublish script).
import { copyFileSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = join(dirname(fileURLToPath(import.meta.url)), '..');
const root = join(here, '..', '..');

copyFileSync(join(root, 'LICENSE'), join(here, 'LICENSE'));

// An .ico file: a 6-byte header (reserved, type, count), then a 16-byte entry for each picture
// (width, height, ..., size at 8, offset at 12); a width of 0 means 256.
const ico = readFileSync(join(root, 'res', 'animelogon.ico'));
const want = 128;
let picture;
for (let i = 0, count = ico.readUInt16LE(4); i < count; ++i) {
  const entry = 6 + 16 * i;
  const width = ico[entry] || 256;
  const size = ico.readUInt32LE(entry + 8);
  const offset = ico.readUInt32LE(entry + 12);
  const bytes = ico.subarray(offset, offset + size);
  const isPng = bytes.length > 8 && bytes.readUInt32BE(0) === 0x89504e47;
  if (width === want && isPng) picture = bytes;
}
if (!picture) {
  console.error(`res/animelogon.ico holds no ${want}-pixel PNG picture for the extension's icon`);
  process.exit(1);
}
writeFileSync(join(here, 'icon.png'), picture);
console.log('LICENSE and icon.png are beside package.json');
