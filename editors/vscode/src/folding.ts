// Folding for component.alc by its structure: an element from its start tag to the line before its
// end tag, a block ({#if}, {#each}, {#key}) from its start to the line before its {:else} or its
// end, a <script> or <style> as one element, and a comment over several lines whole. Plain Node:
// the unit tests run it.

export interface Fold {
  /** Zero-based lines, both folded into the first. */
  start: number;
  end: number;
  comment?: boolean;
}

interface Open {
  /** A tag's name, or a block's: "#if", "#each", "#key". */
  name: string;
  line: number;
}

const nameAt = /[A-Za-z][A-Za-z0-9_.:-]*/y;

export function foldingRanges(text: string): Fold[] {
  const folds: Fold[] = [];
  const open: Open[] = [];
  let i = 0;
  let line = 0;
  const n = text.length;

  // Moves to `to`, counting the lines passed.
  const moveTo = (to: number) => {
    for (; i < to && i < n; ++i) if (text.charCodeAt(i) === 10) ++line;
  };
  const fold = (start: number, last: number, comment = false) => {
    if (last > start) folds.push(comment ? { start, end: last, comment } : { start, end: last });
  };
  // Closes the innermost open `name`, and whatever was left open inside it.
  const close = (name: string, endLine: number) => {
    for (let k = open.length - 1; k >= 0; --k)
      if (open[k].name === name) {
        fold(open[k].line, endLine - 1);
        open.length = k;
        return;
      }
  };
  // The index after the quoted string that starts at `from`: an expression's Lua string, which ends
  // with its line, or an attribute's value, which may go on over lines, has no escapes and may hold
  // {expressions} with strings of their own.
  const skipString = (from: number, attribute = false): number => {
    const quote = text[from];
    let j = from + 1;
    while (j < n && text[j] !== quote) {
      if (attribute) j = text[j] === '{' ? skipBraces(j) : j + 1;
      else if (text[j] === '\n') break;
      else j += text[j] === '\\' ? 2 : 1;
    }
    return Math.min(j + 1, n);
  };
  // The index after the } that closes the { at `from`, strings in it skipped.
  const skipBraces = (from: number): number => {
    let depth = 0;
    for (let j = from; j < n; ) {
      const c = text[j];
      if (c === '"' || c === "'") j = skipString(j);
      else {
        if (c === '{') ++depth;
        else if (c === '}' && --depth === 0) return j + 1;
        ++j;
      }
    }
    return n;
  };

  while (i < n) {
    const c = text[i];
    if (text.startsWith('<!--', i)) {
      const startLine = line;
      const end = text.indexOf('-->', i + 4);
      moveTo(end < 0 ? n : end + 3);
      fold(startLine, line, true);
    } else if (c === '<' && text[i + 1] === '/') {
      nameAt.lastIndex = i + 2;
      const m = nameAt.exec(text);
      if (!m) {
        moveTo(i + 1);
        continue;
      }
      const gt = text.indexOf('>', nameAt.lastIndex);
      const endLine = line;
      close(m[0].toLowerCase(), endLine);
      moveTo(gt < 0 ? n : gt + 1);
    } else if (c === '<') {
      nameAt.lastIndex = i + 1;
      const m = nameAt.exec(text);
      if (!m) {
        moveTo(i + 1);
        continue;
      }
      const name = m[0].toLowerCase();
      const startLine = line;
      // The rest of the start tag, its quoted values and {expressions} passed over whole.
      let j = nameAt.lastIndex;
      while (j < n && text[j] !== '>') {
        if (text[j] === '"' || text[j] === "'") j = skipString(j, true);
        else if (text[j] === '{') j = skipBraces(j);
        else ++j;
      }
      const selfClosing = text[j - 1] === '/';
      moveTo(j + 1);
      if (selfClosing) continue;
      if (name === 'script' || name === 'style') {
        // Lua or CSS up to its end tag: not markup.
        const end = text.toLowerCase().indexOf(`</${name}`, i);
        moveTo(end < 0 ? n : end);
        fold(startLine, line - 1);
        const gt = end < 0 ? n : text.indexOf('>', end);
        moveTo(gt < 0 ? n : gt + 1);
      } else {
        open.push({ name, line: startLine });
      }
    } else if (c === '{') {
      const end = skipBraces(i);
      const inner = text.slice(i + 1, end - 1).trimStart();
      const block = /^([#:/])(if|each|key|else)\b/.exec(inner);
      const here = line;
      if (block && block[1] === '#') open.push({ name: '#' + block[2], line: here });
      else if (block && block[1] === '/') close('#' + block[2], here);
      else if (block && block[1] === ':' && block[2] === 'else') {
        // {:else} ends one branch of the innermost block and starts the next.
        const top = open[open.length - 1];
        if (top && top.name.startsWith('#')) {
          fold(top.line, here - 1);
          top.line = here;
        }
      }
      moveTo(end);
    } else {
      moveTo(i + 1);
    }
  }
  return folds.sort((a, b) => a.start - b.start || a.end - b.end);
}
