// What `alc check --json` and `alc pack --json` print, turned into problems on files. Nothing here
// touches VS Code or the disk (whether a path is a file is asked of the caller), so the unit tests
// run it with plain Node.
//
// alc prints one line of JSON:
//   check: {"ok":bool,"items":[item...]}
//   pack:  {"ok":bool,"out":path|null,"item":item}
// item: {"path","kind":"component"|"theme"|"plugin","format","ok","diagnostics":[...],"summary"}
// diagnostic: {"severity":"error"|"warning"|"note","file":string|null,"line":n|null,
//              "column":null,"message":string,"code":null}
// `file` is relative to the folder checked (the project's root); the readers stop at their first
// error and know its line only, so a whole line is marked.
import * as path from 'path';

export type Severity = 'error' | 'warning' | 'information';

export interface AlcDiagnostic {
  severity?: string;
  file?: string | null;
  line?: number | null;
  column?: number | null;
  message?: string;
  code?: string | null;
}

export interface AlcItem {
  path?: string;
  kind?: string;
  format?: number | null;
  ok?: boolean;
  diagnostics?: AlcDiagnostic[];
  summary?: string | null;
}

export interface AlcReport {
  ok: boolean;
  items: AlcItem[];
}

export interface AlcPack {
  ok: boolean;
  out: string | null;
  item?: AlcItem;
}

/** A problem on one line of a file. */
export interface Problem {
  /** Zero-based. */
  line: number;
  severity: Severity;
  message: string;
  code?: string;
}

// The first line of `stdout` that is a JSON object `accept` takes.
function firstObject<T>(stdout: string, accept: (v: Record<string, unknown>) => boolean): T | undefined {
  for (const line of stdout.split(/\r?\n/)) {
    const text = line.trim();
    if (!text.startsWith('{')) continue;
    try {
      const v: unknown = JSON.parse(text);
      if (v && typeof v === 'object' && !Array.isArray(v) && accept(v as Record<string, unknown>)) return v as T;
    } catch {
      // Not the report.
    }
  }
  return undefined;
}

/** The report `alc check --json` printed, or undefined when it printed none (it could not check). */
export function parseCheck(stdout: string): AlcReport | undefined {
  return firstObject<AlcReport>(stdout, (v) => typeof v.ok === 'boolean' && Array.isArray(v.items));
}

/** What `alc pack --json` printed, or undefined when it printed nothing of the kind. */
export function parsePack(stdout: string): AlcPack | undefined {
  return firstObject<AlcPack>(stdout, (v) => typeof v.ok === 'boolean' && 'out' in v);
}

/** A pack's result as a check's report, for its problems. */
export function packReport(pack: AlcPack): AlcReport {
  return { ok: pack.ok, items: pack.item ? [pack.item] : [] };
}

export function severityOf(severity: string | undefined): Severity {
  if (severity === 'error') return 'error';
  if (severity === 'warning') return 'warning';
  return 'information';
}

export interface MapOptions {
  /** The folder alc checked: the project's root. */
  root: string;
  /** The project's own file, for problems that name no file: component.alc, theme.xml or plugin.xml. */
  mainFile: string;
  /** Whether an absolute path is a file on disk. */
  isFile: (absolute: string) => boolean;
}

function isInside(root: string, target: string): boolean {
  const rel = path.win32.relative(root, target);
  return rel !== '' && !rel.startsWith('..') && !path.win32.isAbsolute(rel);
}

// "lib/x.lua:3" or "lib/x.lua", as alc's own lines name a place.
function place(file: string, line: number | null | undefined): string {
  return typeof line === 'number' && line > 0 ? `${file}:${line}` : file;
}

/**
 * The problems of a report, by the absolute path of the file each is on. A problem names a file on
 * disk: it goes on that file. It names none: on the project's own file. It names something that is
 * not a file on disk (a folder, a component inside a packed .alcomp): on the project's own file's
 * first line, with the name in its words.
 */
export function problemsByFile(report: AlcReport, options: MapOptions): Map<string, Problem[]> {
  const root = path.win32.normalize(options.root);
  const byFile = new Map<string, Problem[]>();
  const add = (file: string, problem: Problem) => {
    const list = byFile.get(file);
    if (list) list.push(problem);
    else byFile.set(file, [problem]);
  };
  for (const item of report.items ?? []) {
    const own = item.kind === 'theme' ? 'theme.xml' : item.kind === 'component' ? 'component.alc' : item.kind === 'plugin' ? 'plugin.xml' : options.mainFile;
    const main = path.win32.join(root, own);
    for (const d of item.diagnostics ?? []) {
      const severity = severityOf(d.severity);
      const words = (d.message ?? '').trim() || 'alc reported a problem without saying what it is';
      const code = d.code ?? undefined;
      const line = typeof d.line === 'number' && d.line > 0 ? d.line - 1 : 0;
      const named = (d.file ?? '').trim();
      if (!named) {
        add(main, { line, severity, message: words, code });
        continue;
      }
      const target = path.win32.isAbsolute(named) ? path.win32.normalize(named) : path.win32.join(root, named);
      if (isInside(root, target) && options.isFile(target)) {
        add(target, { line, severity, message: words, code });
        continue;
      }
      // Not a file here: said on the project's own file, with the place named unless the words do.
      const where = place(named, d.line);
      const message = words.startsWith(named) ? words : `${where}: ${words}`;
      add(main, { line: 0, severity, message, code });
    }
  }
  return byFile;
}

/** "1 error, 2 warnings" for a report; "no problems" when it holds none. */
export function countProblems(report: AlcReport): string {
  let errors = 0;
  let warnings = 0;
  let notes = 0;
  for (const item of report.items ?? [])
    for (const d of item.diagnostics ?? []) {
      const s = severityOf(d.severity);
      if (s === 'error') ++errors;
      else if (s === 'warning') ++warnings;
      else ++notes;
    }
  const parts: string[] = [];
  if (errors) parts.push(`${errors} error${errors === 1 ? '' : 's'}`);
  if (warnings) parts.push(`${warnings} warning${warnings === 1 ? '' : 's'}`);
  if (notes) parts.push(`${notes} note${notes === 1 ? '' : 's'}`);
  return parts.length ? parts.join(', ') : 'no problems';
}

/**
 * A check's result in a few words, for the Projects view: "accepted" (with its warnings, when it
 * has some), or what it refused for ("1 error").
 */
export function resultSummary(report: AlcReport): string {
  const problems = countProblems(report);
  if (!report.ok) return problems === 'no problems' ? 'refused' : problems;
  return problems === 'no problems' ? 'accepted' : `accepted, ${problems}`;
}
