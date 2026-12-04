// Which alc the extension runs, and the command line it runs it with. Nothing here starts a program
// or touches the disk itself (the caller says what is a file), so the unit tests run it with plain
// Node.
//
// The alc used, in order:
//   1. the setting animelogon.alcPath (user settings only: a workspace cannot name a program);
//   2. the project's npm one (node_modules\.bin\alc.cmd in the project's folder or one above it),
//      in a trusted workspace only. npm's alc.cmd runs Node, which runs the alc.exe of the package
//      @animelogon/alc-win32-<arch> beside it; that alc.exe is run directly when it is there;
//   3. the alc.exe that came with the extension (bin\alc.exe in a release's VSIX);
//   4. alc on the PATH (alc.exe, or npm's global alc.cmd).
import * as path from 'path';

export type AlcSource = 'setting' | 'project' | 'extension' | 'PATH';

export interface AlcProgram {
  path: string;
  from: AlcSource;
}

export interface LocateOptions {
  /** animelogon.alcPath, perhaps empty. */
  setting: string;
  /** The project's root, when there is a project. */
  projectRoot?: string;
  /** Whether the workspace is trusted: an untrusted one's node_modules is never run. */
  trusted: boolean;
  /** The extension's own folder. */
  extensionDir: string;
  /** This computer's processor as Node names it: x64 or arm64. */
  arch: string;
  /** The PATH environment variable. */
  pathVariable: string;
  isFile(absolute: string): boolean;
}

export function locateAlc(o: LocateOptions): AlcProgram | undefined {
  const setting = o.setting.trim().replace(/^"(.*)"$/, '$1');
  if (setting) return { path: setting, from: 'setting' };

  if (o.trusted && o.projectRoot) {
    // An x64 alc runs on ARM64 too, emulated: its work is done by the parser, a native program.
    const arches = o.arch === 'arm64' ? ['arm64', 'x64'] : [o.arch];
    for (let dir = path.win32.normalize(o.projectRoot); ; ) {
      const modules = path.win32.join(dir, 'node_modules');
      const shim = path.win32.join(modules, '.bin', 'alc.cmd');
      if (o.isFile(shim)) {
        for (const arch of arches) {
          const exe = path.win32.join(modules, '@animelogon', `alc-win32-${arch}`, 'alc.exe');
          if (o.isFile(exe)) return { path: exe, from: 'project' };
        }
        return { path: shim, from: 'project' };
      }
      const parent = path.win32.dirname(dir);
      if (parent === dir) break;
      dir = parent;
    }
  }

  const bundled = path.win32.join(o.extensionDir, 'bin', 'alc.exe');
  if (o.isFile(bundled)) return { path: bundled, from: 'extension' };

  for (const entry of o.pathVariable.split(';')) {
    const dir = entry.trim().replace(/^"(.*)"$/, '$1');
    if (!dir) continue;
    for (const name of ['alc.exe', 'alc.cmd']) {
      const candidate = path.win32.join(dir, name);
      if (o.isFile(candidate)) return { path: candidate, from: 'PATH' };
    }
  }
  return undefined;
}

/** Whether a program is a batch file, which only cmd.exe runs. */
export function isBatch(program: string): boolean {
  return /\.(cmd|bat)$/i.test(program);
}

/**
 * One argument as Windows programs split their command line (CommandLineToArgvW and the C
 * runtime): quoted when it holds a space, a tab or a quote, or is empty; a quote in it escaped,
 * and the backslashes before a quote or before the closing quote doubled.
 */
export function quoteArgument(a: string, always = false): string {
  if (!always && a !== '' && !/[\s"]/.test(a)) return a;
  let out = '"';
  let slashes = 0;
  for (const c of a) {
    if (c === '\\') {
      ++slashes;
      continue;
    }
    out += '\\'.repeat(c === '"' ? slashes * 2 + 1 : slashes) + c;
    slashes = 0;
  }
  return out + '\\'.repeat(slashes * 2) + '"';
}

// The characters cmd.exe treats specially on a command line. Each is escaped with ^ so that cmd
// passes it on as written; a quote too, so that cmd's own idea of what is quoted never matters.
const cmdSpecial = /([()\][%!^"`<>&|;, *?])/g;

function escapeForCmd(text: string, times: number): string {
  for (let i = 0; i < times; ++i) text = text.replace(cmdSpecial, '^$1');
  return text;
}

/** How to start a program with arguments, without a shell between them. */
export interface Invocation {
  file: string;
  args: string[];
  /** For a batch file: the arguments are a command line for cmd.exe, passed as they are. */
  verbatim: boolean;
}

/**
 * The invocation of `program` with `args`. A program is run directly. A batch file is run by
 * cmd.exe, `cmd /d /s /c "<line>"`, every argument quoted and every character cmd treats specially
 * escaped: twice, since an npm alc.cmd hands its arguments (%*) to cmd once more.
 */
export function invocation(program: string, args: string[], comspec = 'cmd.exe'): Invocation {
  if (!isBatch(program)) return { file: program, args, verbatim: false };
  const line = [escapeForCmd(program, 1), ...args.map((a) => escapeForCmd(quoteArgument(a, true), 2))].join(' ');
  return { file: comspec, args: ['/d', '/s', '/c', `"${line}"`], verbatim: true };
}

/** The whole command line of an invocation, as Windows receives it. */
export function commandLine(i: Invocation): string {
  return [quoteArgument(i.file), ...(i.verbatim ? i.args : i.args.map((a) => quoteArgument(a)))].join(' ');
}
