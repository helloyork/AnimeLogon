// Running alc from the extension: which alc (locate.ts, looked for each time), the mirror it is given,
// the output channel every run is written to, and the words for when alc did not do what it was
// asked.
import * as vscode from 'vscode';
import { isFile } from './disk';
import { AlcProgram, commandLine, locateAlc, Mirror, readMirror } from './locate';
import { RunResult, runAlc } from './run';

/** Where AnimeLogon is downloaded, for messages that it is missing or too old. */
export const RELEASES = 'https://github.com/helloyork/AnimeLogon/releases/latest';

export const NO_ALC = 'alc is not installed: the extension runs it to check, preview and pack components.';

/** The output channel "AnimeLogon": every command line the extension runs, and what came of it. */
export let output: vscode.OutputChannel;
/** The extension's own folder: where alc runs when there is no project or workspace folder. */
export let extensionDir = '';

export function initAlc(context: vscode.ExtensionContext): void {
  extensionDir = context.extensionPath;
  output = vscode.window.createOutputChannel('AnimeLogon');
  context.subscriptions.push(output);
}

export const settings = () => vscode.workspace.getConfiguration('animelogon');

/**
 * Whether the extension may hand the workspace's projects to alc without being asked: only in a
 * workspace the person trusts. In Restricted Mode a folder somebody else made is opened to be looked
 * at, so nothing is checked when a file is opened or saved and no language server runs; a command
 * the person runs is their own asking, and works.
 */
export const checksOnItsOwn = () => vscode.workspace.isTrusted;

// Looked for each time: an alc installed while VS Code runs is used at once.
export function findAlc(): AlcProgram | undefined {
  return locateAlc({
    setting: settings().get<string>('alcPath', ''),
    localAppData: process.env.LOCALAPPDATA ?? '',
    pathVariable: process.env.PATH ?? process.env.Path ?? '',
    isFile,
  });
}

export function mirror(): Mirror {
  return readMirror(settings().get<string>('alcMirror', ''));
}

// What every alc the extension runs gets in its environment: the mirror it downloads from.
export function alcEnvironment(): Record<string, string> {
  const m = mirror();
  return m.url ? { ALC_MIRROR: m.url } : {};
}

/** Runs alc, writing the command line and how it ended to the output channel. */
export async function run(program: AlcProgram, args: string[], cwd: string, timeoutMs: number): Promise<RunResult> {
  output.appendLine(`> ${commandLine(program.path, args)}`);
  const result = await runAlc(program, args, cwd, timeoutMs, alcEnvironment());
  if (result.failure) output.appendLine(`  ${result.failure}`);
  else output.appendLine(`  exit ${result.code}`);
  return result;
}

export function firstLine(text: string): string {
  return (
    text
      .split(/\r?\n/)
      .map((l) => l.trim())
      .find((l) => l) ?? ''
  );
}

// What alc said when it did not do what it was asked, for a message.
export function whyNot(result: RunResult): string {
  return result.failure ?? (firstLine(result.stderr) || firstLine(result.stdout) || `alc ended with exit code ${result.code}`);
}

// A message that alc is missing, with the button that installs it. Not waited for: a notification
// stays until it is closed.
export function offerInstall(words: string): void {
  void vscode.window.showWarningMessage(words, 'Install alc').then((picked) => {
    if (picked) void vscode.commands.executeCommand('animelogon.installAlc');
  });
}

/** The alc to run for a command; when there is none, the offer to install it. */
export function programFor(): AlcProgram | undefined {
  const program = findAlc();
  if (!program) offerInstall(NO_ALC);
  return program;
}

/** A command's alc run that did not do its work: what alc printed to the output, its words in a message. */
export async function failed(what: string, result: RunResult): Promise<void> {
  if (result.stderr.trim()) output.appendLine(result.stderr.trimEnd());
  if (result.stdout.trim()) output.appendLine(result.stdout.trimEnd());
  const picked = await vscode.window.showErrorMessage(`${what}: ${whyNot(result)}`, 'Show Output');
  if (picked) output.show(true);
}
