// The Projects view in the Explorer: every component, theme package and plugin in the workspace, by
// workspace folder when there are several, each with its kind's icon, its kind and the result of its
// last check in this window, opening its main file when selected. Its menus (package.json) run the
// project commands on the item, which they are given as a ProjectNode.
import * as vscode from 'vscode';
import { KIND_ICON, KIND_WORD } from './info';
import { groupByFolder, relativePlace } from './projectList';
import { kindLabel, Project, projectName } from './project';
import { ProjectNode, WorkspaceProjects, workspaceFolders } from './projects';

export const VIEW_ID = 'animelogon.projects';

type Node = { folder: vscode.WorkspaceFolder; projects: Project[] } | ProjectNode;

class ProjectsTree implements vscode.TreeDataProvider<Node> {
  private readonly changed = new vscode.EventEmitter<Node | undefined>();
  readonly onDidChangeTreeData = this.changed.event;

  constructor(private readonly projects: WorkspaceProjects) {}

  refresh(): void {
    this.changed.fire(undefined);
  }

  dispose(): void {
    this.changed.dispose();
  }

  getChildren(node?: Node): Node[] {
    if (node) return 'folder' in node ? node.projects.map((project) => ({ project })) : [];
    const folders = workspaceFolders();
    const groups = groupByFolder(this.projects.all(), folders);
    // One workspace folder (or projects outside every folder alone): the projects themselves.
    if (folders.length <= 1 || (groups.length === 1 && !groups[0].folder)) return groups.flatMap((g) => g.projects.map((project) => ({ project })));
    const nodes: Node[] = [];
    for (const g of groups) {
      const folder = g.folder && vscode.workspace.workspaceFolders?.find((f) => f.uri.fsPath === g.folder!.path);
      if (folder) nodes.push({ folder, projects: g.projects });
      else nodes.push(...g.projects.map((project) => ({ project })));
    }
    return nodes;
  }

  getTreeItem(node: Node): vscode.TreeItem {
    if ('folder' in node) {
      const item = new vscode.TreeItem(node.folder.name, vscode.TreeItemCollapsibleState.Expanded);
      item.iconPath = new vscode.ThemeIcon('root-folder');
      item.tooltip = node.folder.uri.fsPath;
      item.contextValue = 'animelogon.folder';
      return item;
    }
    const p = node.project;
    const result = this.projects.result(p.root);
    const item = new vscode.TreeItem(projectName(p), vscode.TreeItemCollapsibleState.None);
    // The folder, so that the Explorer's decorations (problems, source control) show on the item too.
    item.resourceUri = vscode.Uri.file(p.root);
    item.id = p.root.toLowerCase();
    item.description = result ? `${kindLabel(p.kind)} · ${result.summary}` : kindLabel(p.kind);
    item.iconPath = new vscode.ThemeIcon(KIND_ICON[p.kind], result && !result.ok ? new vscode.ThemeColor('problemsErrorIcon.foreground') : undefined);
    item.tooltip = [
      `${KIND_WORD[p.kind]} ${projectName(p)}`,
      relativePlace(p.root, workspaceFolders()),
      result ? `Last check: ${result.summary}` : 'Not checked in this window yet.',
    ].join('\n');
    item.contextValue = `animelogon.${p.kind}`;
    item.command = { command: 'vscode.open', title: 'Open', arguments: [vscode.Uri.file(p.mainFile)] };
    return item;
  }
}

/** Registers the Projects view, kept current from `projects`. */
export function registerProjectsView(context: vscode.ExtensionContext, projects: WorkspaceProjects): void {
  const tree = new ProjectsTree(projects);
  const view = vscode.window.createTreeView(VIEW_ID, { treeDataProvider: tree, showCollapseAll: false });
  context.subscriptions.push(
    tree,
    view,
    projects.onDidChange(() => tree.refresh()),
    vscode.workspace.onDidChangeWorkspaceFolders(() => tree.refresh()),
  );
}
