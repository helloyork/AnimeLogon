// Update Files List: a plugin's plugin.xml made to list, in its <files> element, every file of the
// plugin folder with its size and SHA-256, as `alc files --json` reads them from the disk. The
// change is a workspace edit of plugin.xml (filesList.ts writes it in the file's own line endings
// and indentation), so it shows in the editor unsaved and Undo takes it back.
import * as path from 'path';
import * as vscode from 'vscode';
import { failed, programFor, run } from './alc';
import { pluginsUnreadable } from './checks';
import { isAtOrInside } from './project';
import { filesEdit, parseFiles } from './filesList';
import { projectFor } from './projects';

/** Lists the plugin's files in its plugin.xml; true when plugin.xml now lists them. */
export async function pluginFilesCommand(arg: unknown): Promise<boolean> {
  const project = await projectFor(arg, ['plugin'], 'Update Files List');
  const program = project && programFor();
  if (!project || !program) return false;
  const name = path.basename(project.root);

  // alc reads the files from the disk: changes not saved are not in the list.
  const unsaved = vscode.workspace.textDocuments.filter(
    (d) => d.isDirty && d.uri.scheme === 'file' && isAtOrInside(project.root, d.uri.fsPath) && d.uri.fsPath.toLowerCase() !== project.mainFile.toLowerCase(),
  );
  if (unsaved.length)
    void vscode.window.showWarningMessage(
      `${unsaved.map((d) => path.basename(d.uri.fsPath)).join(', ')} ${unsaved.length === 1 ? 'has' : 'have'} changes not saved: the list has the files as they are on disk.`,
    );

  const result = await vscode.window.withProgress(
    { location: vscode.ProgressLocation.Notification, title: `alc files: reading the files of ${name}` },
    () => run(program, ['files', '--json', project.root], project.root, 120_000),
  );
  const report = parseFiles(result.stdout);
  if (!report) {
    if (!pluginsUnreadable(result, `alc files ${name}`)) await failed(`alc files ${name}`, result);
    return false;
  }
  if (!report.ok) {
    void vscode.window.showErrorMessage(`alc files could not list the files of ${name}: ${report.error ?? 'it did not say why'}.`);
    return false;
  }

  const doc = await vscode.workspace.openTextDocument(vscode.Uri.file(project.mainFile));
  const plan = filesEdit(doc.getText(), report.files, { eol: doc.eol === vscode.EndOfLine.CRLF ? '\r\n' : '\n' });
  const count = `${report.files.length} file${report.files.length === 1 ? '' : 's'}`;
  if ('problem' in plan) {
    void vscode.window.showErrorMessage(`The files of ${name} were not listed: ${plan.problem}.`);
    return false;
  }
  if ('unchanged' in plan) {
    void vscode.window.showInformationMessage(`plugin.xml lists the ${count} of ${name} already.`);
    return true;
  }
  const range = new vscode.Range(doc.positionAt(plan.edit.start), doc.positionAt(plan.edit.end));
  const edit = new vscode.WorkspaceEdit();
  edit.replace(doc.uri, range, plan.edit.text);
  if (!(await vscode.workspace.applyEdit(edit))) {
    void vscode.window.showErrorMessage(`plugin.xml of ${name} could not be changed.`);
    return false;
  }
  const editor = await vscode.window.showTextDocument(doc, { preview: false });
  const start = doc.positionAt(plan.edit.start);
  const end = doc.positionAt(plan.edit.start + plan.edit.text.length);
  editor.revealRange(new vscode.Range(start, end), vscode.TextEditorRevealType.InCenterIfOutsideViewport);
  void vscode.window.showInformationMessage(
    `${plan.replaced ? 'Replaced' : 'Added'} the <files> element of ${name}'s plugin.xml: ${count}. It is not saved yet; Undo takes it back.`,
  );
  return true;
}
