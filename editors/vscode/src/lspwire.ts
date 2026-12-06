// The Language Server Protocol's framing, apart from VS Code so that the unit tests reach it: each
// message is a "Content-Length: <bytes>" header, an empty line, and that many bytes of UTF-8 JSON.

/** One message as bytes on the wire. */
export function frame(message: unknown): Buffer {
  const body = Buffer.from(JSON.stringify(message), 'utf8');
  return Buffer.concat([Buffer.from(`Content-Length: ${body.length}\r\n\r\n`, 'ascii'), body]);
}

/**
 * Takes whole messages out of what has arrived so far. `buffer` is what was left over last time with
 * the new bytes after it; what is returned keeps what is not a whole message yet. `bad` is set when the
 * bytes cannot be a message (no length in the header), and then nothing more can be read from them.
 */
export function unframe(buffer: Buffer): { messages: unknown[]; rest: Buffer; bad: boolean } {
  const messages: unknown[] = [];
  let rest = buffer;
  for (;;) {
    const end = rest.indexOf('\r\n\r\n');
    if (end < 0) return { messages, rest, bad: false };
    const header = rest.subarray(0, end).toString('ascii');
    const match = /^content-length:\s*(\d+)\s*$/im.exec(header);
    if (!match) return { messages, rest, bad: true };
    const length = Number(match[1]);
    const start = end + 4;
    if (rest.length < start + length) return { messages, rest, bad: false };
    const body = rest.subarray(start, start + length).toString('utf8');
    rest = rest.subarray(start + length);
    try {
      messages.push(JSON.parse(body));
    } catch {
      return { messages, rest, bad: true };
    }
  }
}

/** The documents the language server is told of: a project's files that it reads. */
export function servesFile(fsPath: string, languageId: string): boolean {
  const name = fsPath.replace(/\\/g, '/').split('/').pop()?.toLowerCase() ?? '';
  if (languageId === 'animelogon-component' || name.endsWith('.alc')) return true;
  if (name === 'theme.xml' || name === 'plugin.xml') return true;
  // A component's scripts: lib\<name>.lua beside its component.alc.
  return /\/lib\/[^/]+\.lua$/i.test(fsPath.replace(/\\/g, '/'));
}
