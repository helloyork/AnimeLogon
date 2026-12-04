// AnimeLogon Components: component.alc's language (grammar, snippets, folding), problems from the
// installed AnimeLogon's checker through `alc check --json` whenever a project's file is opened or
// saved, and alc's preview, screenshot, packing and app sandbox as commands. alc does all the
// format work (it hands it to AnimeLogon's parser.exe); the extension only runs it and shows what
// it says. alc is installed apart, by its PowerShell script; the extension offers to run it.
import * as fs from 'fs';
import * as path from 'path';
import * as vscode from 'vscode';
import { parseDoctor, Status, statusOf } from './doctor';
import { foldingRanges } from './folding';
import { AlcProgram, commandLine, installCommand, locateAlc, Mirror, powerShellArguments, readMirror } from './locate';
import { findProject, Project, ProjectFs } from './project';
import { AlcReport, countProblems, packReport, parseCheck, parsePack, Problem, problemsByFile } from './report';
import { Exit, RunResult, runAlc } from './run';
import { Scheduler } from './scheduler';

const LANGUAGE = 'animelogon-component';
const RELEASES = 'https://github.com/helloyork/AnimeLogon/releases/latest';

let extensionDir = '';
let output: vscode.OutputChannel;
let problems: vscode.DiagnosticCollection;
let statusItem: vscode.StatusBarItem;
let scheduler: Scheduler;
let status: Status | undefined;
// The files each project's last report put problems on, by the project's root in lower case.
const reported = new Map<string, Set<string>>();
// Whether the one notification that alc cannot check has been shown.
let warned = false;
// The alc dev terminal of each project, by its root in lower case.
const previews = new Map<string, vscode.Terminal>();
// The terminals installing or updating alc: when one closes, alc is looked for again.
const setups = new Set<vscode.Terminal>();

// --- the disk -------------------------------------------------------------------------------------

function stat(p: string): fs.Stats | undefined {
  try {
    return fs.statSync(p);
  } catch {
    return undefined;
  }
}

const isFile = (p: string) => !!stat(p)?.isFile();

const projectFs: ProjectFs = {
  exists: (p) => !!stat(p),
  isDirectory: (p) => !!stat(p)?.isDirectory(),
  head: (p) => {
    try {
      const fd = fs.openSync(p, 'r');
      try {
        const buffer = Buffer.alloc(64 * 1024);
        return buffer.toString('utf8', 0, fs.readSync(fd, buffer, 0, buffer.length, 0));
      } finally {
        fs.closeSync(fd);
      }
    } catch {
      return undefined;
    }
  },
};

function projectOf(uri: vscode.Uri | undefined): Project | undefined {
  return uri && uri.scheme === 'file' ? findProject(uri.fsPath, projectFs) : undefined;
}

const key = (root: string) => root.toLowerCase();

// --- alc ------------------------------------------------------------------------------------------

const settings = () => vscode.workspace.getConfiguration('animelogon');

// Looked for each time: an alc installed while VS Code runs is used at once.
function findAlc(): AlcProgram | undefined {
  return locateAlc({
    setting: settings().get<string>('alcPath', ''),
    localAppData: process.env.LOCALAPPDATA ?? '',
    pathVariable: process.env.PATH ?? process.env.Path ?? '',
    isFile,
  });
}

function mirror(): Mirror {
  return readMirror(settings().get<string>('alcMirror', ''));
}

// What every alc the extension runs gets in its environment: the mirror it downloads from.
function alcEnvironment(): Record<string, string> {
  const m = mirror();
  return m.url ? { ALC_MIRROR: m.url } : {};
}

const NO_ALC = 'alc is not installed: the extension runs it to check, preview and pack components.';

async function run(program: AlcProgram, args: string[], cwd: string, timeoutMs: number): Promise<RunResult> {
  output.appendLine(`> ${commandLine(program.path, args)}`);
  const result = await runAlc(program, args, cwd, timeoutMs, alcEnvironment());
  if (result.failure) output.appendLine(`  ${result.failure}`);
  else output.appendLine(`  exit ${result.code}`);
  return result;
}

function firstLine(text: string): string {
  return (
    text
      .split(/\r?\n/)
      .map((l) => l.trim())
      .find((l) => l) ?? ''
  );
}

// What alc said when it did not do what it was asked, for a message.
function whyNot(result: RunResult): string {
  return result.failure ?? (firstLine(result.stderr) || firstLine(result.stdout) || `alc ended with exit code ${result.code}`);
}

// --- installing and updating alc ------------------------------------------------------------------

function powerShell(): string {
  return path.join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
}

// Installs alc with its script, in a terminal that stays open at a prompt to show what it printed;
// from the mirror when one is set, else from GitHub.
async function installCommandRun(): Promise<void> {
  const m = mirror();
  if (m.problem) {
    const picked = await vscode.window.showErrorMessage(`alc was not installed: ${m.problem}`, 'Open Settings');
    if (picked) await vscode.commands.executeCommand('workbench.action.openSettings', 'animelogon.alcMirror');
    return;
  }
  const command = installCommand(m.url);
  output.appendLine(`> powershell ${command}`);
  const terminal = vscode.window.createTerminal({
    name: 'Install alc',
    shellPath: powerShell(),
    shellArgs: powerShellArguments(command),
    iconPath: new vscode.ThemeIcon('cloud-download'),
  });
  setups.add(terminal);
  terminal.show();
}

// `alc update` in a terminal, from the mirror when one is set.
async function updateCommandRun(): Promise<void> {
  const program = findAlc();
  if (!program) return offerInstall(NO_ALC);
  const m = mirror();
  if (m.problem) {
    const picked = await vscode.window.showErrorMessage(`alc was not updated: ${m.problem}`, 'Open Settings');
    if (picked) await vscode.commands.executeCommand('workbench.action.openSettings', 'animelogon.alcMirror');
    return;
  }
  output.appendLine(`> ${commandLine(program.path, ['update'])}`);
  const terminal = vscode.window.createTerminal({
    name: 'alc update',
    shellPath: program.path,
    shellArgs: ['update'],
    env: alcEnvironment(),
    iconPath: new vscode.ThemeIcon('cloud-download'),
  });
  setups.add(terminal);
  terminal.show();
}

// A message that alc is missing, with the button that installs it. Not waited for: a notification
// stays until it is closed.
function offerInstall(words: string): void {
  void vscode.window.showWarningMessage(words, 'Install alc').then((picked) => {
    if (picked) void vscode.commands.executeCommand('animelogon.installAlc');
  });
}

// After alc was installed or updated: the status bar and the open projects again.
function lookAgain(): void {
  void refreshStatus(projectOf(vscode.window.activeTextEditor?.document.uri));
  for (const doc of vscode.workspace.textDocuments) requestCheck(doc);
}

// --- problems -------------------------------------------------------------------------------------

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

// Shows a project's report: its problems on their files, and none left on a file the report no
// longer names.
function show(project: Project, report: AlcReport): void {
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
}

// alc could not check (not installed, no parser, took too long): the problems shown stay as they
// were, the status bar says why, and one notification in a session says so.
async function couldNotCheck(project: Project, result: RunResult, noAlc = false): Promise<void> {
  output.appendLine(`  alc could not check ${project.root}: ${whyNot(result)}`);
  if (result.stderr.trim()) output.appendLine(result.stderr.trimEnd());
  await refreshStatus(project);
  if (warned) return;
  warned = true;
  if (noAlc) return offerInstall(NO_ALC);
  const notInstalled = status?.state === 'not-installed';
  const words =
    result.code === Exit.NoParser
      ? `alc cannot check AnimeLogon components here: ${whyNot(result)}`
      : `alc could not check ${path.basename(project.root)}: ${whyNot(result)}`;
  const actions = notInstalled ? ['Get AnimeLogon', 'Doctor'] : ['Doctor'];
  // Not waited for: the notification stays until it is closed, and the next check must not wait.
  void vscode.window.showWarningMessage(words, ...actions).then((picked) => {
    if (picked === 'Get AnimeLogon') void vscode.env.openExternal(vscode.Uri.parse(RELEASES));
    else if (picked === 'Doctor') void vscode.commands.executeCommand('animelogon.doctor');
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
  show(project, report);
  output.appendLine(`  ${project.root}: ${countProblems(report)}`);
  vscode.window.setStatusBarMessage(`$(${report.ok ? 'check' : 'error'}) alc check ${path.basename(project.root)}: ${countProblems(report)}`, 5000);
  if (!status || status.state !== 'ok') void refreshStatus(project);
}

function requestCheck(doc: vscode.TextDocument): void {
  if (doc.uri.scheme !== 'file' || !settings().get<boolean>('checkOnSave', true)) return;
  const project = projectOf(doc.uri);
  if (project) scheduler.request(project.root);
}

// --- the status bar -------------------------------------------------------------------------------

async function refreshStatus(project?: Project): Promise<void> {
  const program = findAlc();
  const cwd = project?.root ?? vscode.workspace.workspaceFolders?.[0]?.uri.fsPath ?? extensionDir;
  if (!program) {
    status = statusOf(undefined, NO_ALC);
  } else {
    const result = await runAlc(program, ['doctor', '--json'], cwd, 30_000, alcEnvironment());
    status = statusOf(parseDoctor(result.stdout), result.failure ?? firstLine(result.stderr));
  }
  statusItem.text = `$(${status.state === 'ok' ? 'check' : 'warning'}) ${status.text}`;
  statusItem.tooltip = status.tooltip;
  statusItem.command = status.state === 'no-alc' ? 'animelogon.installAlc' : 'animelogon.doctor';
  updateStatusVisibility();
}

// The status bar item shows while a component's or theme package's file is in front.
function updateStatusVisibility(): void {
  const doc = vscode.window.activeTextEditor?.document;
  if (status && doc && (doc.languageId === LANGUAGE || projectOf(doc.uri))) statusItem.show();
  else statusItem.hide();
}

// --- commands -------------------------------------------------------------------------------------

// The project a command works on: the file it was given (from the explorer or an editor's title),
// the file in front, or the one project in the workspace (a choice when there are several).
async function projectFor(arg: unknown, need?: 'component'): Promise<Project | undefined> {
  let project = projectOf(arg instanceof vscode.Uri ? arg : vscode.window.activeTextEditor?.document.uri);
  if (!project) {
    const found = await vscode.workspace.findFiles('**/{component.alc,theme.xml}', '**/{node_modules,.alc,.git}/**', 50);
    const projects = new Map<string, Project>();
    for (const uri of found) {
      const p = projectOf(uri);
      if (p && path.dirname(uri.fsPath).toLowerCase() === p.root.toLowerCase()) projects.set(key(p.root), p);
    }
    const list = [...projects.values()].filter((p) => !need || p.kind === need);
    if (list.length === 1) project = list[0];
    else if (list.length > 1) {
      const picked = await vscode.window.showQuickPick(
        list.map((p) => ({ label: path.basename(p.root), description: p.kind === 'component' ? 'component' : 'theme package', detail: p.root, project: p })),
        { placeHolder: 'Which project?' },
      );
      if (!picked) return undefined;
      project = picked.project;
    }
  }
  if (!project) {
    void vscode.window.showWarningMessage(
      need === 'component'
        ? 'Open a component first: a folder with component.alc (alc new makes one).'
        : 'Open a component (a folder with component.alc) or a theme package (a folder with theme.xml) first.',
    );
    return undefined;
  }
  if (need === 'component' && project.kind !== 'component') {
    void vscode.window.showWarningMessage(`${project.root} is a theme package; this runs a component (a folder with component.alc).`);
    return undefined;
  }
  return project;
}

function programFor(): AlcProgram | undefined {
  const program = findAlc();
  if (!program) offerInstall(NO_ALC);
  return program;
}

async function failed(what: string, result: RunResult): Promise<void> {
  if (result.stderr.trim()) output.appendLine(result.stderr.trimEnd());
  if (result.stdout.trim()) output.appendLine(result.stdout.trimEnd());
  const picked = await vscode.window.showErrorMessage(`${what}: ${whyNot(result)}`, 'Show Output');
  if (picked) output.show(true);
}

async function checkCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg);
  if (project) scheduler.request(project.root, 0);
}

async function previewCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, 'component');
  const program = project && programFor();
  if (!project || !program) return;
  // One session a project: a session running is shown; a terminal whose session ended goes.
  const running = previews.get(key(project.root));
  if (running && running.exitStatus === undefined) return running.show();
  running?.dispose();
  // A terminal of its own, so that Ctrl+C ends the session as it does at a prompt.
  output.appendLine(`> ${commandLine(program.path, ['dev', project.root])}`);
  const terminal = vscode.window.createTerminal({
    name: `alc dev: ${path.basename(project.root)}`,
    shellPath: program.path,
    shellArgs: ['dev', project.root],
    cwd: project.root,
    env: alcEnvironment(),
    iconPath: new vscode.ThemeIcon('open-preview'),
  });
  previews.set(key(project.root), terminal);
  terminal.show();
}

async function shotCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, 'component');
  const program = project && programFor();
  if (!project || !program) return;
  const out = path.join(project.root, '.alc', 'build', 'shot.png');
  const result = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc shot: running ${path.basename(project.root)} for a few seconds` },
    () => run(program, ['shot', '-o', out, project.root], project.root, 180_000),
  );
  if (result.code !== Exit.Ok || !isFile(out)) return failed(`alc shot ${path.basename(project.root)}`, result);
  await vscode.commands.executeCommand('vscode.open', vscode.Uri.file(out), { preview: false });
}

async function packCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg);
  const program = project && programFor();
  if (!project || !program) return;
  const result = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc pack: packing ${path.basename(project.root)}` },
    () => run(program, ['pack', '--json', project.root], project.root, 180_000),
  );
  const pack = parsePack(result.stdout);
  if (!pack) return failed(`alc pack ${path.basename(project.root)}`, result);
  show(project, packReport(pack));
  if (!pack.ok || !pack.out) {
    const picked = await vscode.window.showErrorMessage(
      `alc pack refused ${path.basename(project.root)}: ${countProblems(packReport(pack))}.`,
      'Show Problems',
    );
    if (picked) await vscode.commands.executeCommand('workbench.actions.view.problems');
    return;
  }
  const out = pack.out;
  output.appendLine(`  ${out}${pack.item?.summary ? `: ${pack.item.summary}` : ''}`);
  const picked = await vscode.window.showInformationMessage(`Packed ${path.basename(out)} in ${path.dirname(out)}.`, 'Reveal in File Explorer', 'Copy Path');
  if (picked === 'Reveal in File Explorer') await vscode.commands.executeCommand('revealFileInOS', vscode.Uri.file(out));
  else if (picked === 'Copy Path') await vscode.env.clipboard.writeText(out);
}

async function appCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg);
  const program = project && programFor();
  if (!project || !program) return;
  const result = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc app: packing ${path.basename(project.root)} for the AnimeLogon app` },
    () => run(program, ['app', project.root], project.root, 180_000),
  );
  if (result.code !== Exit.Ok) return failed(`alc app ${path.basename(project.root)}`, result);
  void vscode.window.showInformationMessage(firstLine(result.stdout) || `Opened ${path.basename(project.root)} in the AnimeLogon app's sandbox.`);
}

async function doctorCommand(arg: unknown): Promise<void> {
  const project = projectOf(arg instanceof vscode.Uri ? arg : vscode.window.activeTextEditor?.document.uri);
  const program = findAlc();
  output.show(true);
  if (!program) {
    output.appendLine(`${NO_ALC} Install it with AnimeLogon: Install alc, or in PowerShell: ${installCommand(mirror().url)}`);
  } else {
    const from = { setting: 'animelogon.alcPath', installed: 'installed by its script', PATH: 'on the PATH' }[program.from];
    output.appendLine(`alc: ${program.path} (${from})`);
    const m = mirror();
    if (m.url) output.appendLine(`mirror: ${m.url} (animelogon.alcMirror, given to alc as ALC_MIRROR)`);
    if (m.problem) output.appendLine(`mirror: none used: ${m.problem}`);
    const cwd = project?.root ?? vscode.workspace.workspaceFolders?.[0]?.uri.fsPath ?? extensionDir;
    const result = await run(program, ['doctor'], cwd, 30_000);
    if (result.stdout.trim()) output.appendLine(result.stdout.trimEnd());
    if (result.stderr.trim()) output.appendLine(result.stderr.trimEnd());
  }
  await refreshStatus(project);
}

// --- activation -----------------------------------------------------------------------------------

/** What the extension gives other extensions and its integration test: the status bar's state. */
export interface Api {
  status(): Status | undefined;
}

export function activate(context: vscode.ExtensionContext): Api {
  extensionDir = context.extensionPath;
  output = vscode.window.createOutputChannel('AnimeLogon');
  problems = vscode.languages.createDiagnosticCollection('alc');
  statusItem = vscode.window.createStatusBarItem('animelogon.status', vscode.StatusBarAlignment.Left, 0);
  statusItem.name = 'AnimeLogon';
  statusItem.command = 'animelogon.doctor';
  scheduler = new Scheduler(check);

  const command = (id: string, f: (arg: unknown) => Promise<void>) =>
    vscode.commands.registerCommand(id, (arg: unknown) =>
      f(arg).catch((e: unknown) => {
        output.appendLine(String(e instanceof Error ? (e.stack ?? e.message) : e));
        void vscode.window.showErrorMessage(`AnimeLogon: ${e instanceof Error ? e.message : String(e)}`);
      }),
    );

  context.subscriptions.push(
    output,
    problems,
    statusItem,
    { dispose: () => scheduler.dispose() },
    command('animelogon.check', checkCommand),
    command('animelogon.preview', previewCommand),
    command('animelogon.shot', shotCommand),
    command('animelogon.pack', packCommand),
    command('animelogon.app', appCommand),
    command('animelogon.doctor', doctorCommand),
    command('animelogon.installAlc', installCommandRun),
    command('animelogon.updateAlc', updateCommandRun),
    vscode.languages.registerFoldingRangeProvider(LANGUAGE, {
      provideFoldingRanges: (doc) =>
        foldingRanges(doc.getText()).map((f) => new vscode.FoldingRange(f.start, f.end, f.comment ? vscode.FoldingRangeKind.Comment : undefined)),
    }),
    vscode.workspace.onDidSaveTextDocument(requestCheck),
    vscode.workspace.onDidOpenTextDocument(requestCheck),
    vscode.window.onDidChangeActiveTextEditor(updateStatusVisibility),
    vscode.window.onDidCloseTerminal((t) => {
      for (const [root, terminal] of previews) if (terminal === t) previews.delete(root);
      if (setups.delete(t)) lookAgain();
    }),
    vscode.workspace.onDidChangeConfiguration((e) => {
      if (e.affectsConfiguration('animelogon.alcPath') || e.affectsConfiguration('animelogon.alcMirror')) lookAgain();
    }),
  );

  for (const doc of vscode.workspace.textDocuments) requestCheck(doc);
  void refreshStatus(projectOf(vscode.window.activeTextEditor?.document.uri));
  return { status: () => status };
}

export function deactivate(): void {
  scheduler?.dispose();
}
