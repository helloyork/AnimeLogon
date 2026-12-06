// The commands that run alc on a project (Check, Preview, Take Shot, Pack, Open in AnimeLogon, Info)
// and the two that install and update alc. Each project command takes the project it is given or
// finds one (projects.ts, projectFor).
import * as path from 'path';
import * as vscode from 'vscode';
import { restartLanguageServer } from './languageServer';
import { alcEnvironment, extensionDir, failed, findAlc, firstLine, mirror, NO_ALC, offerInstall, output, programFor, run } from './alc';
import { pluginsUnreadable, requestCheck, scheduler, show } from './checks';
import { isFile, key, projectOf } from './disk';
import { commandLine, installCommand, powerShellArguments } from './locate';
import { projectFor } from './projects';
import { countProblems, packReport, parsePack } from './report';
import { Exit } from './run';
import { refreshStatus } from './status';

// The alc dev terminal of each project, by its root in lower case.
const previews = new Map<string, vscode.Terminal>();
// The terminals installing or updating alc: when one closes, alc is looked for again.
const setups = new Set<vscode.Terminal>();

// --- installing and updating alc ------------------------------------------------------------------

function powerShell(): string {
  return path.join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
}

// Installs alc with its script, in a terminal that stays open at a prompt to show what it printed;
// from the mirror when one is set, else from GitHub.
export async function installCommandRun(): Promise<void> {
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
export async function updateCommandRun(): Promise<void> {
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

/** After alc was installed or updated, or its settings changed: the status bar and the open projects again. */
export function lookAgain(): void {
  void restartLanguageServer();
  void refreshStatus(projectOf(vscode.window.activeTextEditor?.document.uri));
  for (const doc of vscode.workspace.textDocuments) requestCheck(doc);
}

/** A terminal closed: a preview's is forgotten, an install's or update's makes the extension look for alc again. */
export function terminalClosed(t: vscode.Terminal): void {
  for (const [root, terminal] of previews) if (terminal === t) previews.delete(root);
  if (setups.delete(t)) lookAgain();
}

// --- the project commands -------------------------------------------------------------------------

export async function checkCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, ['component', 'theme', 'plugin'], 'Check');
  if (project) scheduler.request(project.root, 0);
}

export async function previewCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, ['component'], 'Preview');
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

export async function shotCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, ['component'], 'Take Shot');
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

export async function packCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, ['component', 'theme', 'plugin'], 'Pack');
  const program = project && programFor();
  if (!project || !program) return;
  const result = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc pack: packing ${path.basename(project.root)}` },
    () => run(program, ['pack', '--json', project.root], project.root, 180_000),
  );
  const pack = parsePack(result.stdout);
  if (!pack) {
    if (pluginsUnreadable(result, `alc pack ${path.basename(project.root)}`)) return;
    return failed(`alc pack ${path.basename(project.root)}`, result);
  }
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

export async function appCommand(arg: unknown): Promise<void> {
  const project = await projectFor(arg, ['component', 'theme'], 'Open in AnimeLogon');
  const program = project && programFor();
  if (!project || !program) return;
  const result = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc app: packing ${path.basename(project.root)} for the AnimeLogon app` },
    () => run(program, ['app', project.root], project.root, 180_000),
  );
  if (result.code !== Exit.Ok) return failed(`alc app ${path.basename(project.root)}`, result);
  void vscode.window.showInformationMessage(firstLine(result.stdout) || `Opened ${path.basename(project.root)} in the AnimeLogon app's sandbox.`);
}

export async function infoCommand(arg: unknown): Promise<void> {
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
    const result = await run(program, ['info'], cwd, 30_000);
    if (result.stdout.trim()) output.appendLine(result.stdout.trimEnd());
    if (result.stderr.trim()) output.appendLine(result.stderr.trimEnd());
  }
  await refreshStatus(project);
}
