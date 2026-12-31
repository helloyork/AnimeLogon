// Problems on save: whenever a file of a component, theme package or plugin is opened or saved, the
// project is checked with `alc check --json` (scheduler.ts decides when) and what alc reports is
// shown in the Problems panel, on the file and line it names. A check alc cannot make leaves the
// problems as they were and is said once in a session, never as a problem.
import * as path from 'path';
import * as vscode from 'vscode';
import { checksOnItsOwn, findAlc, NO_ALC, offerInstall, output, RELEASES, run, settings, whyNot, firstLine } from './alc';
import { isFile, key, projectFs, projectOf } from './disk';
import { languageServerRunning } from './languageServer';
import { readsNoPlugins } from './info';
import { findProject, Project } from './project';
import { projects } from './projects';
import { AlcReport, countProblems, parseCheck, Problem, problemsByFile } from './report';
import { Exit, RunResult } from './run';
import { Scheduler } from './scheduler';
import { currentStatus, refreshStatus, setNoPlugins } from './status';

let problems: vscode.DiagnosticCollection;
/** When each project's checks run. */
export let scheduler: Scheduler;
// The files each project's last report put problems on, by the project's root in lower case.
const reported = new Map<string, Set<string>>();
// Whether the one notification that alc cannot check has been shown; plugins have their own.
let warned = false;
let warnedPlugins = false;

export function initChecks(context: vscode.ExtensionContext): void {
  problems = vscode.languages.createDiagnosticCollection('alc');
  scheduler = new Scheduler(check);
  context.subscriptions.push(problems, { dispose: () => scheduler.dispose() });
}

export function disposeChecks(): void {
  scheduler?.dispose();
}

function severity(p: Problem): vscode.DiagnosticSeverity {
  if (p.severity === 'error') return vscode.DiagnosticSeverity.Error;
  if (p.severity === 'warning') return vscode.DiagnosticSeverity.Warning;
  return vscode.DiagnosticSeverity.Information;
}

// The whole line a problem is on: alc knows lines, not columns.
function rangeOf(uri: vscode.Uri, line: number): vscode.Range {
  const doc = vscode.workspace.textDocuments.find((d) => d.uri.toString() === uri.toString());
  if (!doc) return new vscode.Range(line, 0, line, Number.MAX_SAFE_INTEGER);
  const text = doc.lineAt(Math.min(line, doc.lineCount - 1));
  const start = text.isEmptyOrWhitespace ? 0 : text.firstNonWhitespaceCharacterIndex;
  return new vscode.Range(text.lineNumber, start, text.lineNumber, text.range.end.character);
}

/**
 * Shows a project's report: its problems on their files, and none left on a file the report no
 * longer names. The Projects view keeps its result.
 */
export function show(project: Project, report: AlcReport): void {
  // The language server gives the problems while it runs; the check keeps the Projects view's result.
  if (languageServerRunning()) {
    for (const before of reported.get(key(project.root)) ?? []) problems.delete(vscode.Uri.parse(before));
    reported.delete(key(project.root));
    projects.record(project.root, report);
    return;
  }
  const byFile = problemsByFile(report, { root: project.root, mainFile: path.basename(project.mainFile), isFile });
  const now = new Set<string>();
  for (const [file, list] of byFile) {
    const uri = vscode.Uri.file(file);
    now.add(uri.toString());
    problems.set(
      uri,
      list.map((p) => {
        const d = new vscode.Diagnostic(rangeOf(uri, p.line), p.message, severity(p));
        d.source = 'alc';
        if (p.code) d.code = p.code;
        return d;
      }),
    );
  }
  for (const before of reported.get(key(project.root)) ?? []) if (!now.has(before)) problems.delete(vscode.Uri.parse(before));
  reported.set(key(project.root), now);
  projects.record(project.root, report);
}

/**
 * Whether the parser refused a plugin because it reads none (AnimeLogon 1.1.0's). That is said in the
 * status bar while a plugin's file is in front, and in a notification: once in a session for the
 * checks on save, every time for a command the person ran (`command` names it).
 */
export function pluginsUnreadable(result: RunResult, command?: string): boolean {
  if (!readsNoPlugins(result.code, result.stderr)) return false;
  const words = firstLine(result.stderr);
  setNoPlugins(words);
  if (command || !warnedPlugins) {
    if (!command) warnedPlugins = true;
    void vscode.window.showWarningMessage(`${command ?? 'alc cannot check plugins here'}: ${words}`, 'Get AnimeLogon').then((picked) => {
      if (picked) void vscode.env.openExternal(vscode.Uri.parse(RELEASES));
    });
  }
  return true;
}

// alc could not check (not installed, no parser, took too long): the problems shown stay as they
// were, the status bar says why, and one notification in a session says so.
async function couldNotCheck(project: Project, result: RunResult, noAlc = false): Promise<void> {
  output.appendLine(`  alc could not check ${project.root}: ${whyNot(result)}`);
  if (result.stderr.trim()) output.appendLine(result.stderr.trimEnd());
  if (pluginsUnreadable(result)) return;
  await refreshStatus(project);
  if (warned) return;
  warned = true;
  if (noAlc) return offerInstall(NO_ALC);
  const notInstalled = currentStatus()?.state === 'not-installed';
  const words =
    result.code === Exit.NoParser
      ? `alc cannot check AnimeLogon components here: ${whyNot(result)}`
      : `alc could not check ${path.basename(project.root)}: ${whyNot(result)}`;
  const actions = notInstalled ? ['Get AnimeLogon', 'Info'] : ['Info'];
  // Not waited for: the notification stays until it is closed, and the next check must not wait.
  void vscode.window.showWarningMessage(words, ...actions).then((picked) => {
    if (picked === 'Get AnimeLogon') void vscode.env.openExternal(vscode.Uri.parse(RELEASES));
    else if (picked === 'Info') void vscode.commands.executeCommand('animelogon.info');
  });
}

// The scheduler's work: one check of the project at `root`.
async function check(root: string): Promise<void> {
  const project = findProject(root, projectFs);
  if (!project) return;
  const program = findAlc();
  if (!program) return couldNotCheck(project, { stdout: '', stderr: '', failure: NO_ALC }, true);
  const result = await run(program, ['check', '--json', project.root], project.root, 60_000);
  const report = parseCheck(result.stdout);
  if (!report) return couldNotCheck(project, result);
  if (project.kind === 'plugin') setNoPlugins(undefined);
  show(project, report);
  output.appendLine(`  ${project.root}: ${countProblems(report)}`);
  vscode.window.setStatusBarMessage(`$(${report.ok ? 'check' : 'error'}) alc check ${path.basename(project.root)}: ${countProblems(report)}`, 5000);
  if (currentStatus()?.state !== 'ok') void refreshStatus(project);
}

/** Takes away the problems the checks showed: the language server shows them from now on. */
export function hideProblems(): void {
  problems.clear();
  reported.clear();
}

/** Checks the project of a document opened or saved, when checking on save is on and the workspace is trusted. */
export function requestCheck(doc: vscode.TextDocument): void {
  if (doc.uri.scheme !== 'file' || !checksOnItsOwn() || !settings().get<boolean>('checkOnSave', true)) return;
  const project = projectOf(doc.uri);
  if (project) scheduler.request(project.root);
}
