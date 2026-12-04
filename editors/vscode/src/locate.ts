// Which alc the extension runs, the mirror alc downloads from, and the command that installs alc.
// Nothing here starts a program or touches the disk itself (the caller says what is a file), so the
// unit tests run it with plain Node.
//
// alc is installed by its PowerShell script, into %LOCALAPPDATA%\Programs\alc\alc.exe and onto the
// person's PATH, and updates itself (alc update). The alc used, in order:
//   1. the setting animelogon.alcPath (user settings only: a workspace cannot name a program);
//   2. %LOCALAPPDATA%\Programs\alc\alc.exe, where the script puts it: found even before VS Code
//      sees the PATH the script changed;
//   3. alc.exe on the PATH.
import * as path from 'path';

export type AlcSource = 'setting' | 'installed' | 'PATH';

export interface AlcProgram {
  path: string;
  from: AlcSource;
}

export interface LocateOptions {
  /** animelogon.alcPath, perhaps empty. */
  setting: string;
  /** The LOCALAPPDATA environment variable. */
  localAppData: string;
  /** The PATH environment variable. */
  pathVariable: string;
  isFile(absolute: string): boolean;
}

/** The folder install.ps1 puts alc.exe in, under %LOCALAPPDATA%. */
export function installedAlc(localAppData: string): string | undefined {
  return localAppData ? path.win32.join(localAppData, 'Programs', 'alc', 'alc.exe') : undefined;
}

export function locateAlc(o: LocateOptions): AlcProgram | undefined {
  const setting = o.setting.trim().replace(/^"(.*)"$/, '$1');
  if (setting) return { path: setting, from: 'setting' };
  const installed = installedAlc(o.localAppData);
  if (installed && o.isFile(installed)) return { path: installed, from: 'installed' };
  for (const entry of o.pathVariable.split(';')) {
    const dir = entry.trim().replace(/^"(.*)"$/, '$1');
    if (!dir) continue;
    const candidate = path.win32.join(dir, 'alc.exe');
    if (o.isFile(candidate)) return { path: candidate, from: 'PATH' };
  }
  return undefined;
}

/**
 * One argument as Windows programs split their command line (CommandLineToArgvW and the C
 * runtime): quoted when it holds a space, a tab or a quote, or is empty; a quote in it escaped,
 * and the backslashes before a quote or before the closing quote doubled.
 */
export function quoteArgument(a: string): string {
  if (a !== '' && !/[\s"]/.test(a)) return a;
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

/** A program and its arguments as one command line, for the log. */
export function commandLine(program: string, args: string[]): string {
  return [program, ...args].map(quoteArgument).join(' ');
}

// --- the mirror and installing alc ------------------------------------------------------------------

/** Where the files of the release alc-latest are on GitHub, alc's only official source. */
export const OFFICIAL_BASE = 'https://github.com/helloyork/AnimeLogon/releases/download/alc-latest';

export interface Mirror {
  /** The mirror's base URL without a closing slash; undefined when no mirror is set. */
  url?: string;
  /** Why the setting is not a mirror alc can use. */
  problem?: string;
}

/**
 * animelogon.alcMirror read: empty for none, else an https:// base URL under which the files of the
 * release alc-latest are found by the same names (install.ps1, alc-x64.exe, alc-arm64.exe,
 * SHA256SUMS.txt). The URL is taken as the WHATWG URL parser writes it, without a closing slash.
 */
export function readMirror(setting: string): Mirror {
  const text = setting.trim();
  if (!text) return {};
  let url: URL;
  try {
    url = new URL(text);
  } catch {
    return { problem: `animelogon.alcMirror is not a URL: ${text}` };
  }
  if (url.protocol !== 'https:') return { problem: `animelogon.alcMirror must be an https:// URL, not ${text}` };
  if (url.search || url.hash) return { problem: `animelogon.alcMirror must be a base URL, without ? or #: ${text}` };
  if (/["`]/.test(url.href)) return { problem: `animelogon.alcMirror holds a character it cannot: ${text}` };
  return { url: url.href.replace(/\/+$/, '') };
}

/**
 * A PowerShell single-quoted string holding `text` as it is. PowerShell takes the typographic
 * single quotes (U+2018 to U+201B) for ' as well; each is doubled, as ' is.
 */
export function powerShellString(text: string): string {
  return `'${text.replace(/['‘’‚‛]/g, (q) => q + q)}'`;
}

/** The PowerShell command that installs alc, from GitHub or from a mirror's base URL. */
export function installCommand(mirror?: string): string {
  if (!mirror) return `irm ${OFFICIAL_BASE}/install.ps1 | iex`;
  return `$env:ALC_MIRROR = ${powerShellString(mirror)}; irm ${powerShellString(`${mirror}/install.ps1`)} | iex`;
}

/**
 * powershell.exe's command line (after the program) for a terminal that runs `command` and stays
 * open at a prompt, so that what it printed can be read. One string: VS Code passes it as it is.
 */
export function powerShellArguments(command: string): string {
  return `-NoProfile -NoExit -Command ${quoteArgument(command)}`;
}
