// The status bar item: which project the active editor is in, and the AnimeLogon alc works with (or
// what is missing). What alc works with comes from `alc info --json`, run again when alc may have
// changed; the project is read from the active editor each time it changes.
import * as vscode from 'vscode';
import { alcEnvironment, extensionDir, findAlc, firstLine, NO_ALC } from './alc';
import { projectOf } from './disk';
import { parseInfo, Status, statusDisplay, statusOf } from './info';
import { Project, projectName } from './project';
import { runAlc } from './run';

const LANGUAGE = 'animelogon-component';

let item: vscode.StatusBarItem;
let status: Status | undefined;
// alc's words when the parser refused a plugin because it reads none; undefined once it read one.
let noPlugins: string | undefined;
// Whether the item shows now.
let visible = false;

export function initStatus(context: vscode.ExtensionContext): void {
  item = vscode.window.createStatusBarItem('animelogon.status', vscode.StatusBarAlignment.Left, 0);
  item.name = 'AnimeLogon';
  item.command = 'animelogon.info';
  context.subscriptions.push(item);
}

/** What `alc info` last said, as the status bar shows it. */
export function currentStatus(): Status | undefined {
  return status;
}

/** The item's words and whether it shows, for the integration test. */
export function shownStatus(): { text: string; tooltip: string; visible: boolean } | undefined {
  return item && { text: item.text, tooltip: typeof item.tooltip === 'string' ? item.tooltip : '', visible };
}

/** Whether the parser reads plugins, as the last plugin check found: alc's words when it does not. */
export function setNoPlugins(words: string | undefined): void {
  if (noPlugins === words) return;
  noPlugins = words;
  render();
}

/** Runs `alc info --json` (in `project`'s folder when given) and shows what it says. */
export async function refreshStatus(project?: Project): Promise<void> {
  const program = findAlc();
  const cwd = project?.root ?? vscode.workspace.workspaceFolders?.[0]?.uri.fsPath ?? extensionDir;
  if (!program) {
    status = statusOf(undefined, NO_ALC);
  } else {
    const result = await runAlc(program, ['info', '--json'], cwd, 30_000, alcEnvironment());
    status = statusOf(parseInfo(result.stdout), result.failure ?? firstLine(result.stderr));
  }
  render();
}

/**
 * Shows the item while a component's, theme package's or plugin's file is in front (or any .alc
 * file), naming its project.
 */
export function render(): void {
  if (!item) return;
  const doc = vscode.window.activeTextEditor?.document;
  const project = projectOf(doc?.uri);
  if (!status || !doc || !(doc.languageId === LANGUAGE || project)) {
    item.hide();
    visible = false;
    return;
  }
  const shown = statusDisplay(status, project && { kind: project.kind, name: projectName(project), root: project.root }, noPlugins);
  item.text = shown.text;
  item.tooltip = shown.tooltip;
  item.command = status.state === 'no-alc' ? 'animelogon.installAlc' : 'animelogon.info';
  item.show();
  visible = true;
}
