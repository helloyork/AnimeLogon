// New Project: a component or theme package made by `alc new` from one of the templates the installed
// AnimeLogon offers (`alc templates --json`), in a folder the person picks, under a name alc new
// takes; then the offer to open it. Run with { template, parent, name } (all optional), it asks only
// for what it is not given; run on a folder from the Explorer, that folder is the parent.
import * as path from 'path';
import * as vscode from 'vscode';
import { extensionDir, failed, output, programFor, run } from './alc';
import { pathState, projectFs, projectOf } from './disk';
import { folderNameProblem, parseTemplates, suggestedName, targetProblem, Template } from './newProjectRules';
import { findProject, kindLabel } from './project';
import { folderOf, parentChoices } from './projectList';
import { projects, workspaceFolders } from './projects';
import { Exit } from './run';

export interface NewProjectArgs {
  /** A template's name, as alc templates lists it. */
  template?: string;
  /** The folder the project's folder is made in. */
  parent?: string;
  /** The project's folder's name. */
  name?: string;
}

function argsOf(arg: unknown): NewProjectArgs {
  if (arg instanceof vscode.Uri) return arg.scheme === 'file' ? { parent: arg.fsPath } : {};
  if (!arg || typeof arg !== 'object') return {};
  const a = arg as Record<string, unknown>;
  const text = (v: unknown) => (typeof v === 'string' && v ? v : undefined);
  return { template: text(a.template), parent: text(a.parent), name: text(a.name) };
}

async function pickTemplate(templates: Template[]): Promise<Template | undefined> {
  const picked = await vscode.window.showQuickPick(
    templates.map((t) => ({ label: t.name, description: kindLabel(t.kind), detail: t.about, template: t })),
    { title: 'AnimeLogon: New Project (1/3)', placeHolder: 'Which template does it start from?', matchOnDescription: true, matchOnDetail: true },
  );
  return picked?.template;
}

async function browse(): Promise<string | undefined> {
  const picked = await vscode.window.showOpenDialog({
    canSelectFolders: true,
    canSelectFiles: false,
    canSelectMany: false,
    openLabel: 'Make the Project Here',
    title: 'The folder the new project goes in',
    defaultUri: vscode.workspace.workspaceFolders?.[0]?.uri,
  });
  return picked?.[0]?.fsPath;
}

async function pickParent(): Promise<string | undefined> {
  await projects.ready;
  const choices = parentChoices(projectOf(vscode.window.activeTextEditor?.document.uri), workspaceFolders(), projects.all());
  if (!choices.length) return browse();
  const folders = workspaceFolders();
  const items: Array<vscode.QuickPickItem & { folder?: string }> = choices.map((c) => {
    const inside = folderOf(c, folders);
    const rel = inside ? path.win32.relative(inside.path, c) : '';
    return {
      label: `$(folder) ${rel ? path.win32.basename(c) : (inside?.name ?? path.win32.basename(c))}`,
      description: inside ? (folders.length > 1 ? `${inside.name}: ${rel || '.'}` : rel || 'workspace folder') : c,
      folder: c,
    };
  });
  items.push({ label: '$(folder-opened) Browse…', description: 'another folder' });
  const picked = await vscode.window.showQuickPick(items, { title: 'AnimeLogon: New Project (2/3)', placeHolder: 'Which folder does it go in?' });
  if (!picked) return undefined;
  return picked.folder ?? browse();
}

function nameProblem(parent: string, name: string): string | undefined {
  return folderNameProblem(name) ?? targetProblem(name, pathState(path.win32.join(parent, name)));
}

async function askName(parent: string, template: Template): Promise<string | undefined> {
  const value = suggestedName(template.name, (n) => pathState(path.win32.join(parent, n)) !== 'none');
  return vscode.window.showInputBox({
    title: 'AnimeLogon: New Project (3/3)',
    prompt: `The name of the folder made in ${parent}`,
    value,
    valueSelection: [0, value.length],
    validateInput: (n) => nameProblem(parent, n),
  });
}

// What to do with the new project: open its main file when the workspace has it, else open or add its folder.
function offerOpen(target: string, template: Template): void {
  const main = findProject(target, projectFs)?.mainFile;
  const name = path.win32.basename(target);
  const openMain = main ? `Open ${path.win32.basename(main)}` : undefined;
  if (folderOf(target, workspaceFolders())) {
    void vscode.window
      .showInformationMessage(`Made the ${kindLabel(template.kind)} ${name} from the template ${template.name}.`, ...(openMain ? [openMain] : []))
      .then((picked) => {
        if (picked && main) void vscode.window.showTextDocument(vscode.Uri.file(main), { preview: false });
      });
    return;
  }
  const uri = vscode.Uri.file(target);
  void vscode.window
    .showInformationMessage(
      `Made the ${kindLabel(template.kind)} ${name} in ${path.win32.dirname(target)}, outside the workspace.`,
      'Open Folder',
      'Open in New Window',
      'Add to Workspace',
    )
    .then((picked) => {
      if (picked === 'Open Folder') void vscode.commands.executeCommand('vscode.openFolder', uri, { forceReuseWindow: true });
      else if (picked === 'Open in New Window') void vscode.commands.executeCommand('vscode.openFolder', uri, { forceNewWindow: true });
      else if (picked === 'Add to Workspace') {
        vscode.workspace.updateWorkspaceFolders(vscode.workspace.workspaceFolders?.length ?? 0, null, { uri });
        if (main) void vscode.window.showTextDocument(vscode.Uri.file(main), { preview: false });
      }
    });
}

/** Makes a project; its folder's path when it was made. */
export async function newProjectCommand(arg: unknown): Promise<string | undefined> {
  const given = argsOf(arg);
  const program = programFor();
  if (!program) return undefined;

  const listed = await run(program, ['templates', '--json'], given.parent ?? workspaceFolders()[0]?.path ?? extensionDir, 30_000);
  const templates = parseTemplates(listed.stdout);
  if (!templates?.length) {
    await failed('alc templates', listed);
    return undefined;
  }
  let template: Template | undefined;
  if (given.template) {
    template = templates.find((t) => t.name === given.template);
    if (!template) {
      void vscode.window.showErrorMessage(`There is no template "${given.template}": the installed AnimeLogon offers ${templates.map((t) => t.name).join(', ')}.`);
      return undefined;
    }
  } else {
    template = await pickTemplate(templates);
    if (!template) return undefined;
  }

  const parent = given.parent ?? (await pickParent());
  if (!parent) return undefined;
  let name = given.name;
  if (name) {
    const problem = nameProblem(parent, name);
    if (problem) {
      void vscode.window.showErrorMessage(`No project was made: ${problem}`);
      return undefined;
    }
  } else {
    name = await askName(parent, template);
    if (!name) return undefined;
  }

  const target = path.win32.join(parent, name);
  const from = template.name;
  const made = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc new: making ${name} from the template ${from}` },
    () => run(program, ['new', target, '--template', from], parent, 60_000),
  );
  if (made.code !== Exit.Ok) {
    await failed(`alc new ${name}`, made);
    return undefined;
  }
  if (made.stdout.trim()) output.appendLine(made.stdout.trimEnd());
  await projects.refresh();
  offerOpen(target, template);
  return target;
}
