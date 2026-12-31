// AnimeLogon Components: component.alc's language (grammar, snippets, folding), problems from the
// installed AnimeLogon's checker through `alc check --json` whenever a project's file is opened or
// saved, the workspace's components, theme packages and plugins in a Projects view and on their
// folders' menus, and alc's preview, screenshot, packing, app sandbox and project templates as
// commands. alc does all the format work (it hands it to AnimeLogon's parser.exe); the extension only
// runs it and shows what it says. alc is installed apart, by its PowerShell script; the extension
// offers to run it.
//
// This file only wires the parts together:
//   alc.ts           running alc, the output channel     checks.ts       problems on open and save
//   status.ts        the status bar item                  commands.ts     the project commands, Install/Update alc
//   projects.ts      the workspace's projects, context keys, the project a command acts on
//   projectsView.ts  the Projects view                    newProject.ts   New Project
//   pluginFiles.ts   Update Files List (a plugin's <files>)
//   languageServer.ts, lsp.ts  the installed AnimeLogon's language server through alc lsp, where it has one
import * as vscode from 'vscode';
import { initAlc, output } from './alc';
import { disposeChecks, hideProblems, initChecks, requestCheck } from './checks';
import {
  appCommand,
  checkCommand,
  infoCommand,
  installCommandRun,
  lookAgain,
  packCommand,
  previewCommand,
  shotCommand,
  terminalClosed,
  updateCommandRun,
} from './commands';
import { projectOf } from './disk';
import { foldingRanges } from './folding';
import { initLanguageServer, languageServerRunning, restartLanguageServer, stopLanguageServer } from './languageServer';
import { Status } from './info';
import { newProjectCommand } from './newProject';
import { pluginFilesCommand } from './pluginFiles';
import { Project } from './project';
import { initProjects } from './projects';
import { registerProjectsView } from './projectsView';
import { currentStatus, initStatus, refreshStatus, render, shownStatus } from './status';

const LANGUAGE = 'animelogon-component';

/** What the extension gives other extensions and its integration test. */
export interface Api {
  /** The status bar's state. */
  status(): Status | undefined;
  /** The status bar item's words and whether it shows. */
  statusBar(): { text: string; tooltip: string; visible: boolean } | undefined;
  /** The workspace's projects, once the first search has ended. */
  projects(): Promise<readonly Project[]>;
  /** The project paths each context key holds. */
  contextPaths(): Readonly<Record<string, readonly string[]>>;
  /** The last result shown for a project in the Projects view. */
  result(root: string): { ok: boolean; summary: string } | undefined;
  /** Whether the language server runs. */
  languageServer(): boolean;
}

export function activate(context: vscode.ExtensionContext): Api {
  initAlc(context);
  initStatus(context);
  initChecks(context);
  // While the language server runs it shows the problems; when it ends, the checks show them again.
  initLanguageServer(context, (running) => {
    if (running) hideProblems();
    else for (const doc of vscode.workspace.textDocuments) requestCheck(doc);
  });
  const projects = initProjects(context);
  registerProjectsView(context, projects);

  // A command's failure is written to the output and said in a message; its result is passed on.
  const command = <T>(id: string, f: (arg: unknown) => Promise<T>) =>
    vscode.commands.registerCommand(id, (arg: unknown) =>
      f(arg).catch((e: unknown) => {
        output.appendLine(String(e instanceof Error ? (e.stack ?? e.message) : e));
        void vscode.window.showErrorMessage(`AnimeLogon: ${e instanceof Error ? e.message : String(e)}`);
        return undefined;
      }),
    );

  context.subscriptions.push(
    command('animelogon.check', checkCommand),
    command('animelogon.preview', previewCommand),
    command('animelogon.shot', shotCommand),
    command('animelogon.pack', packCommand),
    command('animelogon.app', appCommand),
    command('animelogon.info', infoCommand),
    command('animelogon.installAlc', installCommandRun),
    command('animelogon.updateAlc', updateCommandRun),
    command('animelogon.newProject', newProjectCommand),
    command('animelogon.pluginFiles', pluginFilesCommand),
    command('animelogon.refreshProjects', () => projects.refresh()),
    vscode.languages.registerFoldingRangeProvider(LANGUAGE, {
      provideFoldingRanges: (doc) =>
        foldingRanges(doc.getText()).map((f) => new vscode.FoldingRange(f.start, f.end, f.comment ? vscode.FoldingRangeKind.Comment : undefined)),
    }),
    vscode.workspace.onDidSaveTextDocument(requestCheck),
    vscode.workspace.onDidOpenTextDocument(requestCheck),
    vscode.window.onDidChangeActiveTextEditor(render),
    vscode.window.onDidCloseTerminal(terminalClosed),
    // Restricted Mode left: what a trusted workspace gets from the start.
    vscode.workspace.onDidGrantWorkspaceTrust(() => {
      for (const doc of vscode.workspace.textDocuments) requestCheck(doc);
      void restartLanguageServer();
    }),
    vscode.workspace.onDidChangeConfiguration((e) => {
      if (e.affectsConfiguration('animelogon.alcPath') || e.affectsConfiguration('animelogon.alcMirror')) lookAgain();
      else if (e.affectsConfiguration('animelogon.languageServer')) void restartLanguageServer();
    }),
  );

  for (const doc of vscode.workspace.textDocuments) requestCheck(doc);
  void restartLanguageServer();
  void refreshStatus(projectOf(vscode.window.activeTextEditor?.document.uri));
  return {
    status: currentStatus,
    statusBar: shownStatus,
    projects: async () => {
      await projects.ready;
      return projects.all();
    },
    contextPaths: () => projects.contextPaths(),
    result: (root) => projects.result(root),
    languageServer: languageServerRunning,
  };
}

export async function deactivate(): Promise<void> {
  disposeChecks();
  await stopLanguageServer();
}
