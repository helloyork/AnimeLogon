// The language server, where the installed AnimeLogon has one (lsp.ts): started with the extension
// in a workspace the person trusts (and when they come to trust it), and again whenever alc is looked
// for anew (installed, updated, animelogon.alcPath or alcMirror changed) or animelogon.languageServer
// is turned back on. While it runs, the problems of the files it
// is told of come from it as they are typed: the checks on save then leave the Problems panel to it
// and only keep the Projects view's results. Without one, the checks on save show problems as before.
import * as vscode from 'vscode';
import { alcEnvironment, checksOnItsOwn, findAlc, firstLine, output, settings } from './alc';
import { LanguageClient } from './lsp';

let client: LanguageClient | undefined;
let changed: (running: boolean) => void = () => undefined;

export function languageServerRunning(): boolean {
  return client?.isRunning ?? false;
}

/** `onChange` is told each time the server starts or ends. */
export function initLanguageServer(context: vscode.ExtensionContext, onChange: (running: boolean) => void): void {
  changed = onChange;
  context.subscriptions.push({ dispose: () => void stopLanguageServer() });
}

export async function stopLanguageServer(): Promise<void> {
  const c = client;
  client = undefined;
  if (!c) return;
  await c.stop();
  c.dispose();
  changed(false);
}

let starting = Promise.resolve();

/** Starts the server, or starts it again; one start at a time. */
export function restartLanguageServer(): Promise<void> {
  starting = starting.then(async () => {
    await stopLanguageServer();
    // The server reads the workspace's projects as they are typed: not in Restricted Mode.
    if (!checksOnItsOwn() || !settings().get<boolean>('languageServer', true)) return;
    const program = findAlc();
    if (!program) return;
    const c: LanguageClient = new LanguageClient(program.path, { ...process.env, ...alcEnvironment() }, output, (why) => {
      output.appendLine(`The language server ended: ${firstLine(why)}`);
      if (client !== c) return;
      client = undefined;
      changed(false);
    });
    const why = await c.start();
    if (why) {
      output.appendLine(`No language server (${firstLine(why)}): problems come from alc check when a file is saved.`);
      c.dispose();
      return;
    }
    client = c;
    changed(true);
  });
  return starting;
}
