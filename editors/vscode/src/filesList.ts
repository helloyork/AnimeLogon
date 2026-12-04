// A plugin's <files> element, written into its plugin.xml from what `alc files --json` lists. alc
// prints one line:
//   {"ok":bool,"error":string|null,"files":[{"path","bytes","sha256"}...],"xml":string|null}
// The element is written by the extension rather than pasted from "xml", so that it takes the
// file's own line endings and indentation. It replaces the <files> element that is there, or is
// put where the format has it, as the last child of <plugin>. Nothing here touches VS Code or the
// disk, so the unit tests run it with plain Node.

export interface PluginFile {
  path: string;
  bytes: number;
  sha256: string;
}

export interface FilesReport {
  ok: boolean;
  error?: string | null;
  files: PluginFile[];
}

/** What `alc files --json` printed, or undefined when it printed nothing of the kind. */
export function parseFiles(stdout: string): FilesReport | undefined {
  for (const line of stdout.split(/\r?\n/)) {
    const text = line.trim();
    if (!text.startsWith('{')) continue;
    try {
      const v = JSON.parse(text) as Record<string, unknown>;
      if (!v || typeof v.ok !== 'boolean' || !Array.isArray(v.files)) continue;
      const files = (v.files as Array<Record<string, unknown>>)
        .filter((f) => f && typeof f.path === 'string')
        .map((f) => ({ path: f.path as string, bytes: Number(f.bytes ?? 0), sha256: String(f.sha256 ?? '') }));
      return { ok: v.ok, error: typeof v.error === 'string' ? v.error : null, files };
    } catch {
      // Not the line alc files prints.
    }
  }
  return undefined;
}

/** A replacement of the text between two offsets. */
export interface TextEdit {
  start: number;
  end: number;
  text: string;
}

export type FilesPlan =
  | { edit: TextEdit; replaced: boolean }
  /** plugin.xml lists these files already, as they would be written. */
  | { unchanged: true }
  /** Why plugin.xml cannot take the element. */
  | { problem: string };

interface Tag {
  name: string;
  start: number;
  /** Just after the tag's ">". */
  end: number;
  closing: boolean;
  selfClosing: boolean;
  /** How many elements hold the tag: 0 for the root's own tags. */
  depth: number;
}

// The tags of an XML text, in order, with comments, CDATA sections, processing instructions and
// the doctype stepped over, so that a <files> in a comment is not taken for the element.
function tags(text: string): Tag[] {
  const out: Tag[] = [];
  let depth = 0;
  let i = 0;
  const skipTo = (end: string, from: number) => {
    const at = text.indexOf(end, from);
    return at < 0 ? text.length : at + end.length;
  };
  while (i < text.length) {
    const lt = text.indexOf('<', i);
    if (lt < 0) break;
    if (text.startsWith('<!--', lt)) i = skipTo('-->', lt + 4);
    else if (text.startsWith('<![CDATA[', lt)) i = skipTo(']]>', lt + 9);
    else if (text.startsWith('<?', lt)) i = skipTo('?>', lt + 2);
    else if (text.startsWith('<!', lt)) i = skipTo('>', lt + 2);
    else {
      const closing = text[lt + 1] === '/';
      const name = /^[A-Za-z_:][\w.:-]*/.exec(text.slice(lt + (closing ? 2 : 1), lt + 200))?.[0];
      if (!name) {
        i = lt + 1;
        continue;
      }
      // To the ">" that ends the tag, past any in quoted attribute values.
      let j = lt + 1;
      let quote = '';
      for (; j < text.length; ++j) {
        const c = text[j];
        if (quote) {
          if (c === quote) quote = '';
        } else if (c === '"' || c === "'") quote = c;
        else if (c === '>') break;
      }
      const end = Math.min(j + 1, text.length);
      const selfClosing = !closing && text[j - 1] === '/';
      if (closing) --depth;
      out.push({ name, start: lt, end, closing, selfClosing, depth });
      if (!closing && !selfClosing) ++depth;
      i = end;
    }
  }
  return out;
}

const escapeAttribute = (v: string) => v.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');

function lineStart(text: string, offset: number): number {
  return text.lastIndexOf('\n', offset - 1) + 1;
}

// The whitespace before a tag when nothing else is before it on its line; undefined otherwise.
function ownLineIndent(text: string, offset: number): string | undefined {
  const before = text.slice(lineStart(text, offset), offset);
  return /^[ \t]*$/.test(before) ? before : undefined;
}

export interface FilesOptions {
  /** The line ending to write; by default the text's first. */
  eol?: string;
}

/**
 * The edit that makes plugin.xml's <files> element list `files`: replacing the element that is there
 * (its first, when the file has several, which the format refuses anyway), or putting one before
 * </plugin>. Its lines are indented one step more than <plugin>'s children, a step being what the
 * file uses (two spaces when it shows none).
 */
export function filesEdit(text: string, files: readonly PluginFile[], options: FilesOptions = {}): FilesPlan {
  const eol = options.eol ?? (/\r\n|\n/.exec(text)?.[0] || '\r\n');
  const all = tags(text);
  const plugin = all.find((t) => t.depth === 0 && !t.closing);
  if (!plugin || plugin.name !== 'plugin') return { problem: 'plugin.xml has no <plugin> element' };
  if (plugin.selfClosing) return { problem: 'the <plugin> element of plugin.xml is empty (<plugin .../>): it has no children for <files> to join' };
  const pluginEnd = all.find((t) => t.closing && t.depth === 0 && t.name === 'plugin' && t.start > plugin.start);
  if (!pluginEnd) return { problem: 'the <plugin> element of plugin.xml has no end (</plugin>)' };
  const children = all.filter((t) => t.depth === 1 && !t.closing && t.start > plugin.start && t.start < pluginEnd.start);

  // The step: how much further in than <plugin> its first child on a line of its own is.
  const pluginIndent = ownLineIndent(text, plugin.start) ?? '';
  let step = '  ';
  for (const c of children) {
    const indent = ownLineIndent(text, c.start);
    if (indent !== undefined && indent.length > pluginIndent.length && indent.startsWith(pluginIndent)) {
      step = indent.slice(pluginIndent.length);
      break;
    }
  }

  const element = children.find((t) => t.name === 'files');
  let elementEnd: number | undefined;
  if (element) {
    if (element.selfClosing) elementEnd = element.end;
    else elementEnd = all.find((t) => t.closing && t.depth === 1 && t.start > element.start)?.end;
    if (elementEnd === undefined) return { problem: 'the <files> element of plugin.xml has no end (</files>)' };
  }

  const filesIndent = (element && ownLineIndent(text, element.start)) ?? pluginIndent + step;
  let fileIndent = filesIndent + step;
  if (element && !element.selfClosing) {
    const first = all.find((t) => t.depth === 2 && !t.closing && t.start > element.start && t.start < elementEnd!);
    const indent = first ? ownLineIndent(text, first.start) : undefined;
    if (indent !== undefined && indent.length > filesIndent.length && indent.startsWith(filesIndent)) fileIndent = indent;
  }

  const lines = [`${filesIndent}<files>`];
  for (const f of files)
    lines.push(`${fileIndent}<file path="${escapeAttribute(f.path)}" bytes="${Math.trunc(f.bytes)}" sha256="${escapeAttribute(f.sha256)}"/>`);
  lines.push(`${filesIndent}</files>`);
  const block = lines.join(eol);

  if (element) {
    // From the start of its line when it has the line to itself, so that its indentation is written anew.
    const own = ownLineIndent(text, element.start) !== undefined;
    const start = own ? lineStart(text, element.start) : element.start;
    const replacement = own ? block : block.slice(filesIndent.length);
    if (text.slice(start, elementEnd) === replacement) return { unchanged: true };
    return { edit: { start, end: elementEnd!, text: replacement }, replaced: true };
  }
  // Before </plugin>: on the lines above it when it has its line to itself, else with </plugin> moved
  // to a line of its own.
  if (ownLineIndent(text, pluginEnd.start) !== undefined) {
    const at = lineStart(text, pluginEnd.start);
    return { edit: { start: at, end: at, text: block + eol }, replaced: false };
  }
  return { edit: { start: pluginEnd.start, end: pluginEnd.start, text: eol + block + eol + pluginIndent }, replaced: false };
}
