// node program-digest.mjs <program> <header> <name>
//
// Writes `header` with the constant `name`: the SHA-256 of the 64-bit program or library `program` as
// Authenticode takes it, which signing the file does not change. beside.h (common/) computes the same of the
// file a program finds beside itself. The header is written only when the digest has changed, so that signing
// `program` between two builds does not have what includes it compiled and linked again.
import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname } from 'node:path';

const [program, header, name] = process.argv.slice(2);
if (!program || !header || !/^\w+$/.test(name ?? '')) throw new Error('usage: program-digest.mjs <program> <header> <name>');

const bytes = readFileSync(program);
const pe = bytes.readUInt32LE(0x3c);
if (bytes.toString('latin1', 0, 2) !== 'MZ' || bytes.toString('latin1', pe, pe + 4) !== 'PE\0\0' || bytes.readUInt16LE(pe + 24) !== 0x20b)
  throw new Error(`${program} is no 64-bit program`);
const optional = pe + 24;
const checksum = optional + 64;
const entry = optional + 112 + 4 * 8;
const signature = bytes.readUInt32LE(entry);
const length = bytes.readUInt32LE(entry + 4);
if (length ? signature + length !== bytes.length : signature !== 0) throw new Error(`${program} holds something after its signature`);
const end = length ? signature : bytes.length;
// A signer first pads a file to a multiple of eight bytes, which would change the digest. Linkers write
// whole sectors, so there is nothing to pad.
if (end % 8) throw new Error(`${program} is ${end} bytes long, which signing would change`);

const digest = createHash('sha256')
  .update(bytes.subarray(0, checksum))
  .update(bytes.subarray(checksum + 4, entry))
  .update(bytes.subarray(entry + 8, end))
  .digest('hex');

const text = `// Written by cmake/program-digest.mjs.\n#pragma once\nconstexpr wchar_t ${name}[] = L"${digest}";\n`;
let have = '';
try {
  have = readFileSync(header, 'utf8');
} catch {
  // Not written yet.
}
if (have !== text) {
  mkdirSync(dirname(header), { recursive: true });
  writeFileSync(header, text);
}
