// The workspace's projects: every component, theme package and plugin in the workspace folders, found
// by their main files and kept current as files and folders come and go; the result of each one's
// last check; the context keys the menus' `when` clauses read; and the project a command acts on.
//
// Context keys (each list holds the projects' roots and main files, as the Explorer's resourcePath
// has them):
//   animelogon.componentPaths, animelogon.themePaths, animelogon.pluginPaths, animelogon.projectPaths
//   animelogon.hasProjects   the workspace has a project now
//   animelogon.showProjects  the workspace has had one in this window: the Projects view stays, with
//                            its New Project welcome, when the last one goes
//   animelogon.scanned       the first search has ended
import * as path from 'path';
import * as vscode from 'vscode';
import { output } from './alc';
import { isDirectory, key, projectFs, projectOf, stat } from './disk';
import { chooseProject, describeKinds, Folder, pickItems } from './projectList';
import {
  findProject,
  isAtOrInside,
  isMainFileName,
  KINDS,
  kindLabel,
  MAIN_FILE,
  MAIN_FILES_GLOB,
  Project,
  ProjectKind,
  projectName,
  projectsFromFiles,
} from './project';
import { AlcReport, resultSummary } from './report';

/** Folders no project is looked for in: packages, alc's work folders, repositories' own. */
const EXCLUDE = '**/{node_modules,.alc,.git}/**';
const IGNORED_SEGMENT = /[\\/](node_modules|\.alc|\.git)([\\/]|$)/i;

export interface CheckResult {
  ok: boolean;
  /** "accepted", "accepted, 1 warning", "2 errors". */
  summary: string;
}

/** A tree item of the Projects view, as commands run from it are given it. */
export interface ProjectNode {
  project: Project;
}

export function workspaceFolders(): Folder[] {
  return (vscode.workspace.workspaceFolders ?? []).filter((f) => f.uri.scheme === 'file').map((f) => ({ name: f.name, path: f.uri.fsPath }));
}

const same = (a: string, b: string) => a.toLowerCase() === b.toLowerCase();

// A path as the Explorer's resourcePath may have it: as found, and with the drive letter VS Code writes.
function variants(p: string): string[] {
  const fsPath = vscode.Uri.file(p).fsPath;
  return fsPath === p ? [p] : [p, fsPath];
}

export class WorkspaceProjects implements vscode.Disposable {
  private list: Project[] = [];
  private readonly results = new Map<string, CheckResult>();
  private readonly changed = new vscode.EventEmitter<void>();
  private readonly disposables: vscode.Disposable[] = [this.changed];
  private timer: NodeJS.Timeout | undefined;
  private scanning: Promise<void> | undefined;
  private again = false;
  private everShown = false;
  private paths: Record<ProjectKind | 'all', string[]> = { component: [], theme: [], plugin: [], all: [] };
  /** Fires when the list or a project's last result changes. */
  readonly onDidChange = this.changed.event;
  /** Settles when the first search has ended. */
  readonly ready: Promise<void>;

  constructor() {
    const watcher = vscode.workspace.createFileSystemWatcher('**/*');
    this.disposables.push(
      watcher,
      watcher.onDidCreate((uri) => this.created(uri)),
      watcher.onDidDelete((uri) => this.deleted(uri)),
      watcher.onDidChange((uri) => this.contentChanged(uri)),
      vscode.workspace.onDidChangeWorkspaceFolders(() => this.schedule()),
      vscode.workspace.onDidRenameFiles(() => this.schedule()),
    );
    this.ready = this.scan();
  }

  dispose(): void {
    if (this.timer) clearTimeout(this.timer);
    for (const d of this.disposables) d.dispose();
  }

  /** The projects found, in the order of their roots. */
  all(): readonly Project[] {
    return this.list;
  }

  /** The result of the project's last check or pack in this window, when it had one. */
  result(root: string): CheckResult | undefined {
    return this.results.get(key(root));
  }

  /** Keeps a check's or a pack's result for the project at `root`. */
  record(root: string, report: AlcReport): void {
    const next = { ok: report.ok, summary: resultSummary(report) };
    const before = this.results.get(key(root));
    this.results.set(key(root), next);
    if (!before || before.ok !== next.ok || before.summary !== next.summary) this.changed.fire();
  }

  /** The lists the context keys hold, for the integration test. */
  contextPaths(): Readonly<Record<ProjectKind | 'all', readonly string[]>> {
    return this.paths;
  }

  /** Searches the workspace again now. */
  refresh(): Promise<void> {
    return this.scan();
  }

  /** Searches the workspace again in a moment: one search for a burst of changes. */
  schedule(): void {
    if (this.timer) clearTimeout(this.timer);
    this.timer = setTimeout(() => {
      this.timer = undefined;
      void this.scan();
    }, 300);
  }

  private scan(): Promise<void> {
    if (this.scanning) {
      this.again = true;
      return this.scanning;
    }
    this.scanning = (async () => {
      do {
        this.again = false;
        let found: vscode.Uri[];
        try {
          found = await vscode.workspace.findFiles(MAIN_FILES_GLOB, EXCLUDE, 10_000);
        } catch (e) {
          // A search that fails leaves the list as it was; the next change searches again.
          output.appendLine(`The search for projects failed: ${e instanceof Error ? e.message : String(e)}`);
          return;
        }
        this.publish(projectsFromFiles(found.filter((u) => u.scheme === 'file').map((u) => u.fsPath), projectFs));
      } while (this.again);
    })().finally(() => (this.scanning = undefined));
    return this.scanning;
  }

  private publish(next: Project[]): void {
    const unchanged = next.length === this.list.length && next.every((p, i) => p.root === this.list[i].root && p.kind === this.list[i].kind);
    this.list = next;
    if (next.length) this.everShown = true;
    const paths: Record<ProjectKind | 'all', string[]> = { component: [], theme: [], plugin: [], all: [] };
    for (const p of next) {
      const own = [...variants(p.root), ...variants(p.mainFile)];
      paths[p.kind].push(...own);
      paths.all.push(...own);
    }
    this.paths = paths;
    for (const kind of KINDS) void vscode.commands.executeCommand('setContext', `animelogon.${kind}Paths`, paths[kind]);
    void vscode.commands.executeCommand('setContext', 'animelogon.projectPaths', paths.all);
    void vscode.commands.executeCommand('setContext', 'animelogon.hasProjects', next.length > 0);
    void vscode.commands.executeCommand('setContext', 'animelogon.showProjects', this.everShown);
    void vscode.commands.executeCommand('setContext', 'animelogon.scanned', true);
    if (!unchanged) this.changed.fire();
  }

  // --- what the file watcher reports ---------------------------------------------------------------

  private created(uri: vscode.Uri): void {
    if (uri.scheme !== 'file' || IGNORED_SEGMENT.test(uri.fsPath)) return;
    if (isMainFileName(path.win32.basename(uri.fsPath))) return this.schedule();
    // A folder moved in is reported alone, not with what it holds: a project's folder is known by its file.
    if (isDirectory(uri.fsPath) && Object.values(MAIN_FILE).some((name) => stat(path.win32.join(uri.fsPath, name)))) this.schedule();
  }

  private deleted(uri: vscode.Uri): void {
    if (uri.scheme !== 'file' || IGNORED_SEGMENT.test(uri.fsPath)) return;
    // A folder deleted or moved away is reported alone, not with what it held.
    if (isMainFileName(path.win32.basename(uri.fsPath)) || this.list.some((p) => isAtOrInside(uri.fsPath, p.root))) this.schedule();
  }

  // theme.xml and plugin.xml make a project only when they look like AnimeLogon's: an edit can change that.
  private contentChanged(uri: vscode.Uri): void {
    if (uri.scheme !== 'file' || IGNORED_SEGMENT.test(uri.fsPath)) return;
    const name = path.win32.basename(uri.fsPath).toLowerCase();
    if (name !== MAIN_FILE.theme && name !== MAIN_FILE.plugin) return;
    const listed = this.list.some((p) => same(p.mainFile, uri.fsPath));
    const project = findProject(uri.fsPath, projectFs);
    if (listed !== !!(project && same(project.mainFile, uri.fsPath))) this.schedule();
  }
}

/** The workspace's projects; made when the extension starts. */
export let projects: WorkspaceProjects;

export function initProjects(context: vscode.ExtensionContext): WorkspaceProjects {
  projects = new WorkspaceProjects();
  context.subscriptions.push(projects);
  return projects;
}

function isNode(arg: unknown): arg is ProjectNode {
  const p = (arg as ProjectNode | undefined)?.project;
  return !!p && typeof p.root === 'string' && typeof p.kind === 'string';
}

/**
 * The project a command works on. Given a file or folder (from the Explorer or an editor's title) or
 * a Projects view item: its project. Given none: the active editor's project, else the workspace's
 * only project of a kind the command works on, else the one the person picks among them.
 * `command` is the command's title, for the messages.
 */
export async function projectFor(arg: unknown, kinds: readonly ProjectKind[], command: string): Promise<Project | undefined> {
  const given = isNode(arg) ? arg.project : arg instanceof vscode.Uri ? projectOf(arg) : undefined;
  const fits = `${command} works on ${describeKinds(kinds)}`;
  if (given) {
    if (kinds.includes(given.kind)) return given;
    void vscode.window.showWarningMessage(`${given.root} is a ${kindLabel(given.kind)}; ${fits}.`);
    return undefined;
  }
  await projects.ready;
  const choice = chooseProject(kinds, projectOf(vscode.window.activeTextEditor?.document.uri), projects.all());
  if ('project' in choice) return choice.project;
  if ('pick' in choice) {
    const picked = await vscode.window.showQuickPick(pickItems(choice.pick, workspaceFolders()), {
      title: `AnimeLogon: ${command}`,
      placeHolder: 'Which project?',
      matchOnDescription: true,
      matchOnDetail: true,
    });
    return picked?.project;
  }
  if (choice.wrongKind) {
    void vscode.window.showWarningMessage(`${projectName(choice.wrongKind)} is a ${kindLabel(choice.wrongKind.kind)}; ${fits}.`);
    return undefined;
  }
  // New Project makes components and theme packages; a plugin is written by hand.
  const canMake = kinds.some((k) => k !== 'plugin');
  const words = `${fits}: open one first${canMake ? ', or make one with New Project' : ''}.`;
  void vscode.window.showWarningMessage(words, ...(canMake ? ['New Project…'] : [])).then((picked) => {
    if (picked) void vscode.commands.executeCommand('animelogon.newProject');
  });
  return undefined;
}
