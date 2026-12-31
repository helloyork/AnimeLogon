// A smoke test inside VS Code, for --extensionTestsPath=<this folder>: opens a component, checks
// that component.alc is the extension's language and folds, plants an error and waits for alc's
// problem on its line, takes it away and waits for the problem to go, and checks that a check alc
// cannot make (no parser) leaves the problems as they were. VS Code exits with 0 when run() ends
// and 1 when it throws.
//
// It reads the environment:
//   ALC_IT_COMPONENT  a copy of a valid component's folder (format2-minimal), changed by the test;
//   ALC_IT_RESULT     a JSON file the test writes its steps and result to (optional);
//   ALC_IT_COMMANDS   when set, Pack, Take Shot and Preview are run too (Preview opens a window);
//   ALC_IT_THEME      a copy of the skill's example theme package, checked too (optional);
//   ALC_IT_SAMPLE     a component.alc whose highlighting is checked (optional), its tokens written
//                     to ALC_IT_TOKENS when that is set;
//   ALC_IT_SETUP      when set, alc is made to be missing (a LOCALAPPDATA and a PATH of the test's
//                     own) and Install alc and Update alc are run against a mirror nothing answers
//                     on, so that nothing is downloaded or installed;
//   ALC_IT_PLUGIN     a plugin folder whose plugin.xml has no <files> yet, beside the component in
//                     the folder VS Code opens: the workspace's projects, the context keys, problems
//                     on plugin.xml, Update Files List and its undo, New Project and a project's
//                     folder deleted are checked (optional);
//   ALC_IT_OLD_PARSER with ALC_IT_PLUGIN, a parser that reads no plugins: a plugin's check by it
//                     puts no problem and the status bar says so (optional);
//   ALC_IT_LINGER     seconds to stay open at the end, the Projects view shown and the plugin's
//                     plugin.xml in front, after the step "lingering": time for a screenshot (optional);
//   ALC_IT_LSP        when set, the language server is checked too: it needs a parser that has one
//                     (AnimeLogon 1.2 on); the checks on save are checked with it turned off;
//   ALC_IT_RESTRICTED when set, VS Code was started with workspace trust on and the folder not
//                     trusted (Restricted Mode): only that nothing is checked on its own, that no
//                     language server runs and that the Check command still checks are checked;
//   ALC_PARSER        as alc reads it, when the parser is not the installed AnimeLogon's.
//
// Run it with the installed VS Code, a profile of its own and no other extensions:
//   Code.exe --user-data-dir=<new folder> --extensions-dir=<new folder> --disable-extensions
//     --extensionDevelopmentPath=<editors\vscode> --extensionTestsPath=<editors\vscode\out\test\integration>
// with animelogon.alcPath set to an alc.exe in that profile's settings.json.
import { execFileSync } from 'child_process';
import * as fs from 'fs';
import * as path from 'path';
import * as vscode from 'vscode';

interface Result {
  ok: boolean;
  steps: string[];
  error?: string;
}

const result: Result = { ok: false, steps: [] };

function write(): void {
  const file = process.env.ALC_IT_RESULT;
  if (file) fs.writeFileSync(file, JSON.stringify(result, null, 2));
}

function step(words: string): void {
  result.steps.push(words);
  write();
}

function check(condition: unknown, words: string): void {
  if (!condition) throw new Error(words);
}

const pause = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

async function until<T>(what: string, f: () => T | undefined | false, seconds: number): Promise<T> {
  const end = Date.now() + seconds * 1000;
  for (;;) {
    const value = f();
    if (value !== undefined && value !== false) return value;
    if (Date.now() > end) throw new Error(`waited ${seconds} s for ${what}`);
    await pause(200);
  }
}

const alcProblems = (uri: vscode.Uri) => vscode.languages.getDiagnostics(uri).filter((d) => d.source === 'alc');
const serverProblems = (uri: vscode.Uri) => vscode.languages.getDiagnostics(uri).filter((d) => d.source === 'AnimeLogon');

async function setLanguageServer(on: boolean, api: Api): Promise<void> {
  await vscode.workspace.getConfiguration('animelogon').update('languageServer', on, vscode.ConfigurationTarget.Global);
  await until(`the language server ${on ? 'to start' : 'to stop'}`, () => api.languageServer() === on, 30);
}

// The language server (ALC_IT_LSP): problems as the text is typed, without saving, on the word they
// are about; completion, hover, definition and the outline of component.alc.
async function languageServer(uri: vscode.Uri, doc: vscode.TextDocument, api: Api): Promise<void> {
  await setLanguageServer(true, api);
  step('the language server runs');
  const lines = doc.getText().split(/\r?\n/);
  const line = lines.findIndex((l) => l.includes('<p>{Settings.words}</p>'));
  // The server marks the attribute the element has not got.
  const column = lines[line].indexOf('<p>') + '<p '.length;
  const typed = async (from: string, to: string) => {
    const at = doc.getText().indexOf(from);
    const edit = new vscode.WorkspaceEdit();
    edit.replace(doc.uri, new vscode.Range(doc.positionAt(at), doc.positionAt(at + from.length)), to);
    check(await vscode.workspace.applyEdit(edit), 'the edit was not applied');
  };
  await typed('<p>{Settings.words}</p>', '<p fade="1">{Settings.words}</p>');
  const problem = await until('a problem from the language server', () => serverProblems(uri)[0], 30);
  check(doc.isDirty, 'component.alc was saved');
  check(problem.range.start.line === line && problem.range.start.character === column, `the problem is at ${JSON.stringify(problem.range.start)}`);
  check(problem.range.end.character > column, 'the problem marks nothing');
  check(alcProblems(uri).length === 0, 'the checks on save show problems beside the language server');
  step(`typed, not saved: problem at line ${line}, columns ${problem.range.start.character}-${problem.range.end.character}: ${problem.message}`);
  await typed('<p fade="1">', '<p>');
  await until('the problem to go as it is typed away', () => serverProblems(uri).length === 0, 30);
  step('typed away: the problem went');

  const at = new vscode.Position(line, lines[line].indexOf('Settings.') + 'Settings.'.length);
  const list = await vscode.commands.executeCommand<vscode.CompletionList>('vscode.executeCompletionItemProvider', uri, at, '.');
  const labels = list.items.map((i) => (typeof i.label === 'string' ? i.label : i.label.label));
  check(labels.includes('words'), `completion after Settings.: ${JSON.stringify(labels.slice(0, 20))}`);
  step(`completion after Settings.: ${labels.filter((l) => l === 'words').join(', ')}`);
  const word = new vscode.Position(line, at.character + 2);
  const hovers = await vscode.commands.executeCommand<vscode.Hover[]>('vscode.executeHoverProvider', uri, word);
  const words = hovers.flatMap((h) => h.contents.map((c) => (typeof c === 'string' ? c : 'value' in c ? c.value : ''))).join(' ');
  check(/Settings\.words/.test(words) && /<text>/.test(words), `hover: ${words}`);
  step(`hover: ${words.split('\n')[0]}`);
  const declared = lines.findIndex((l) => l.includes('id="words"'));
  const places = await vscode.commands.executeCommand<(vscode.Location | vscode.LocationLink)[]>('vscode.executeDefinitionProvider', uri, word);
  const target = places[0] && ('range' in places[0] ? places[0].range : places[0].targetRange);
  check(target && target.start.line === declared, `definition: ${JSON.stringify(places)}`);
  step(`definition: line ${target!.start.line}`);
  const symbols = await vscode.commands.executeCommand<vscode.DocumentSymbol[]>('vscode.executeDocumentSymbolProvider', uri);
  const settings = symbols.find((s) => s.name === 'settings');
  check(settings && settings.children.some((c) => c.name === 'words'), `outline: ${JSON.stringify(symbols.map((s) => s.name))}`);
  step(`outline: ${symbols.map((s) => s.name).join(', ')}`);
  await doc.save();
  await setLanguageServer(false, api);
  step('the language server stopped again for the checks on save');
}

async function replace(doc: vscode.TextDocument, from: string, to: string): Promise<void> {
  const at = doc.getText().indexOf(from);
  check(at >= 0, `component.alc holds no ${from}`);
  const edit = new vscode.WorkspaceEdit();
  edit.replace(doc.uri, new vscode.Range(doc.positionAt(at), doc.positionAt(at + from.length)), to);
  check(await vscode.workspace.applyEdit(edit), 'the edit was not applied');
  check(await doc.save(), 'component.alc was not saved');
}

// Pack, Take Shot and Preview on the component (ALC_IT_COMMANDS set): they run alc pack, alc shot
// and alc dev, which opens a window on the desktop VS Code runs on, so this is for a desktop of the
// test's own.
async function commands(folder: string, uri: vscode.Uri): Promise<void> {
  const build = path.join(folder, '.alc', 'build');
  const pack = path.join(build, `${path.basename(folder)}.alcomp`);
  // Its message waits to be closed: the command is not waited for.
  void vscode.commands.executeCommand('animelogon.pack', uri);
  await until('the package', () => fs.existsSync(pack), 120);
  step(`Pack made ${path.relative(folder, pack)} (${fs.statSync(pack).size} bytes)`);

  const shot = path.join(build, 'shot.png');
  await vscode.commands.executeCommand('animelogon.shot', uri);
  check(fs.existsSync(shot), 'Take Shot made no shot.png');
  const tab = await until(
    'shot.png open',
    () =>
      vscode.window.tabGroups.all
        .flatMap((g) => g.tabs)
        .find((t) => (t.input as { uri?: vscode.Uri } | undefined)?.uri?.fsPath.toLowerCase() === shot.toLowerCase()),
    30,
  );
  step(`Take Shot made shot.png (${fs.statSync(shot).size} bytes) and opened it: ${tab.label}`);

  await vscode.commands.executeCommand('animelogon.preview', uri);
  const terminal = await until('the alc dev terminal', () => vscode.window.terminals.find((t) => t.name === `alc dev: ${path.basename(folder)}`), 10);
  const pid = await terminal.processId;
  await pause(8000);
  check(terminal.exitStatus === undefined, `alc dev ended by itself: ${JSON.stringify(terminal.exitStatus)}`);
  // Ctrl+C, as typed in the terminal, ends the session.
  terminal.sendText('\x03', false);
  const exit = await until('alc dev to end after Ctrl+C', () => terminal.exitStatus, 30);
  step(`Preview ran alc dev in a terminal (pid ${pid}) for 8 s; Ctrl+C ended it with exit code ${exit.code}`);
  terminal.dispose();
}

// The command line of a running process, as Windows has it.
function commandLineOf(pid: number): string {
  const powerShell = path.join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
  return execFileSync(powerShell, ['-NoProfile', '-Command', `(Get-CimInstance Win32_Process -Filter 'ProcessId=${pid}').CommandLine`], {
    encoding: 'utf8',
    windowsHide: true,
  }).trim();
}

// alc missing, installed and updated (ALC_IT_SETUP set). alc is made to be missing by a LOCALAPPDATA
// and a PATH of the test's own, which the extension reads each time it looks for alc; Install alc
// runs against an https:// mirror nothing answers on, and "installing" is copying the alc.exe of
// animelogon.alcPath to where the script would put it.
async function setup(folder: string, uri: vscode.Uri, doc: vscode.TextDocument, api: { status(): { state: string; text: string } | undefined }): Promise<void> {
  const config = () => vscode.workspace.getConfiguration('animelogon');
  const alc = config().get<string>('alcPath', '');
  check(alc && fs.existsSync(alc), 'ALC_IT_SETUP needs animelogon.alcPath set to an alc.exe');
  const saved = { LOCALAPPDATA: process.env.LOCALAPPDATA, PATH: process.env.PATH };
  const local = path.join(path.dirname(folder), 'localappdata');
  fs.mkdirSync(local, { recursive: true });
  process.env.LOCALAPPDATA = local;
  process.env.PATH = path.join(process.env.SystemRoot ?? 'C:\\Windows', 'System32');
  try {
    await config().update('alcPath', '', vscode.ConfigurationTarget.Global);
    await replace(doc, '<p>{Settings.words}</p>', '<p fade="1">{Settings.words}</p>');
    await until('the status to say alc is not installed', () => api.status()?.state === 'no-alc', 60);
    check(alcProblems(uri).length === 0, 'a problem without alc');
    step(`no alc: the status bar says "${api.status()!.text}"`);

    const before = vscode.window.terminals.length;
    await config().update('alcMirror', 'http://127.0.0.1:1/alc', vscode.ConfigurationTarget.Global);
    // Its error message waits to be closed: the command is not waited for.
    void vscode.commands.executeCommand('animelogon.installAlc');
    await pause(2000);
    check(vscode.window.terminals.length === before, 'Install alc ran with an http:// mirror');
    step('Install alc refused an http:// mirror');

    await config().update('alcMirror', "https://127.0.0.1:1/it's/", vscode.ConfigurationTarget.Global);
    await vscode.commands.executeCommand('animelogon.installAlc');
    const install = await until('the Install alc terminal', () => vscode.window.terminals.find((t) => t.name === 'Install alc'), 10);
    const pid = await install.processId;
    check(pid, 'the Install alc terminal has no process');
    const line = commandLineOf(pid!);
    const want = "$env:ALC_MIRROR = 'https://127.0.0.1:1/it''s'; irm 'https://127.0.0.1:1/it''s/install.ps1' | iex";
    check(line.includes(want) && /powershell\.exe/i.test(line), `Install alc runs ${line}`);
    step(`Install alc runs: ${line}`);
    await pause(4000);

    // alc where the script puts it; closing the terminal looks for it again, without a reload.
    const installed = path.join(local, 'Programs', 'alc', 'alc.exe');
    fs.mkdirSync(path.dirname(installed), { recursive: true });
    fs.copyFileSync(alc, installed);
    install.dispose();
    await until('the status to say AnimeLogon', () => api.status()?.state === 'ok', 60);
    const problem = await until('the problem from alc again', () => alcProblems(uri)[0], 60);
    step(`after Install alc's terminal closed: the status bar says "${api.status()!.text}", and the problem is back on line ${problem.range.start.line}`);

    await vscode.commands.executeCommand('animelogon.updateAlc');
    const update = await until('the alc update terminal', () => vscode.window.terminals.find((t) => t.name === 'alc update'), 10);
    const options = update.creationOptions as vscode.TerminalOptions;
    check(options.shellPath?.toLowerCase() === installed.toLowerCase(), `alc update runs ${options.shellPath}`);
    check(JSON.stringify(options.shellArgs) === '["update"]', `alc update's arguments are ${JSON.stringify(options.shellArgs)}`);
    check(options.env?.ALC_MIRROR === "https://127.0.0.1:1/it's", `alc update's ALC_MIRROR is ${options.env?.ALC_MIRROR}`);
    const exit = await until('alc update to end', () => update.exitStatus, 60);
    step(`Update alc ran ${options.shellPath} update with ALC_MIRROR=${options.env?.ALC_MIRROR}; exit code ${exit.code}`);
    update.dispose();

    await replace(doc, '<p fade="1">', '<p>');
    await until('the problem to go', () => alcProblems(uri).length === 0, 60);
  } finally {
    process.env.LOCALAPPDATA = saved.LOCALAPPDATA;
    process.env.PATH = saved.PATH;
    await config().update('alcPath', alc, vscode.ConfigurationTarget.Global);
    await config().update('alcMirror', undefined, vscode.ConfigurationTarget.Global);
  }
}

// A theme package (ALC_IT_THEME, a copy of the skill's example theme): a problem in a component it
// carries goes on that file, theme.xml staying XML.
async function theme(folder: string): Promise<void> {
  const file = vscode.Uri.file(path.join(folder, 'components', 'weekday.xml'));
  const doc = await vscode.workspace.openTextDocument(file);
  await vscode.window.showTextDocument(doc);
  const xml = await vscode.workspace.openTextDocument(vscode.Uri.file(path.join(folder, 'theme.xml')));
  check(xml.languageId === 'xml', `theme.xml is ${xml.languageId}`);
  await replace(doc, '<panel', '<panle');
  const problem = await until('a problem in the theme package', () => alcProblems(file)[0], 60);
  const line = doc.getText().split(/\r?\n/).findIndex((l) => l.includes('</panel>'));
  check(problem.range.start.line === line, `the theme's problem is on line ${problem.range.start.line}, not ${line}`);
  step(`theme package: problem on components\\weekday.xml line ${problem.range.start.line}: ${problem.message}`);
  await replace(doc, '<panle', '<panel');
  await until("the theme's problem to go", () => alcProblems(file).length === 0, 60);
  step("theme package: the problem went");
}

interface Api {
  status(): { state: string; text: string } | undefined;
  statusBar(): { text: string; tooltip: string; visible: boolean } | undefined;
  projects(): Promise<ReadonlyArray<{ root: string; kind: string }>>;
  contextPaths(): Readonly<Record<string, readonly string[]>>;
  result(root: string): { ok: boolean; summary: string } | undefined;
  languageServer(): boolean;
}

const same =(a: string, b: string) => a.toLowerCase() === b.toLowerCase();

// The workspace's projects (ALC_IT_PLUGIN, a plugin beside the component in the folder VS Code opened).
async function folders(component: string, plugin: string, api: Api): Promise<void> {
  const all = await api.projects();
  const kindOf = (root: string) => all.find((p) => same(p.root, root))?.kind;
  check(kindOf(component) === 'component', `the component is listed as ${kindOf(component)}: ${JSON.stringify(all)}`);
  check(kindOf(plugin) === 'plugin', `the plugin is listed as ${kindOf(plugin)}: ${JSON.stringify(all)}`);
  step(`Projects: ${all.map((p) => `${path.basename(p.root)} (${p.kind})`).join(', ')}`);
  const paths = api.contextPaths();
  // As the Explorer's resourcePath has a folder: the drive letter as VS Code writes it.
  const explorer = (p: string) => vscode.Uri.file(p).fsPath;
  check(paths.plugin.includes(explorer(plugin)), `animelogon.pluginPaths: ${JSON.stringify(paths.plugin)}`);
  check(paths.plugin.includes(explorer(path.join(plugin, 'plugin.xml'))), `animelogon.pluginPaths has no plugin.xml: ${JSON.stringify(paths.plugin)}`);
  check(paths.component.includes(explorer(component)), `animelogon.componentPaths: ${JSON.stringify(paths.component)}`);
  check(!paths.component.includes(explorer(plugin)), 'the plugin is in animelogon.componentPaths');
  step(`context keys: ${paths.all.length} paths, the plugin's folder in pluginPaths (${explorer(plugin)})`);

  // A plugin's file opened: alc checks the plugin, and the status bar names it.
  const xml = vscode.Uri.file(path.join(plugin, 'plugin.xml'));
  const doc = await vscode.workspace.openTextDocument(xml);
  await vscode.window.showTextDocument(doc);
  const problem = await until('a problem on plugin.xml', () => alcProblems(xml)[0], 60);
  check(/<files>/.test(problem.message), `the plugin's problem says ${problem.message}`);
  step(`plugin: problem on plugin.xml line ${problem.range.start.line}: ${problem.message}`);
  const bar = await until('the status bar to name the plugin', () => (api.statusBar()?.text.includes(path.basename(plugin)) ? api.statusBar() : undefined), 30);
  check(bar.visible && bar.text.startsWith('$(plug) '), `the status bar says ${JSON.stringify(bar)}`);
  step(`status bar: "${bar.text}"`);
  await until("the plugin's result", () => api.result(plugin), 30);
  step(`Projects view result: ${api.result(plugin)!.summary}`);

  // Update Files List: plugin.xml edited in its own line endings, unsaved, and Undo takes it back.
  const before = doc.getText();
  const listed = await vscode.commands.executeCommand<boolean>('animelogon.pluginFiles', vscode.Uri.file(plugin));
  check(listed === true, `Update Files List returned ${listed}`);
  const after = doc.getText();
  check(doc.isDirty, 'plugin.xml was saved by Update Files List');
  check(/\n {2}<files>\r?\n {4}<file path="engine\/x64\/harbour\.exe" bytes="\d+" sha256="[0-9a-f]{64}"\/>/.test(after), `plugin.xml became:\n${after}`);
  check(before.includes('\r\n') && after.includes('\r\n') && !/[^\r]\n/.test(after), "plugin.xml's CRLF line endings changed");
  await vscode.commands.executeCommand('undo');
  check(doc.getText() === before, `Undo left plugin.xml as:\n${doc.getText()}`);
  step(`Update Files List wrote <files> (${after.split('<file ').length - 1} files) unsaved; Undo took it back`);
  check((await vscode.commands.executeCommand<boolean>('animelogon.pluginFiles', vscode.Uri.file(plugin))) === true, 'Update Files List failed the second time');
  check(await doc.save(), 'plugin.xml was not saved');
  await until("the plugin's problem to go", () => alcProblems(xml).length === 0, 60);
  await until('the plugin accepted', () => api.result(plugin)?.summary === 'accepted', 30);
  step('saved with its <files>: no problem, and the Projects view says accepted');
  check((await vscode.commands.executeCommand<boolean>('animelogon.pluginFiles', xml)) === true && !doc.isDirty, 'a list already right was written again');
  step('Update Files List again: nothing to change');

  // New Project in the workspace, found by the file watcher; its folder deleted, gone again.
  const workspace = vscode.workspace.workspaceFolders![0].uri.fsPath;
  const made = await vscode.commands.executeCommand<string | undefined>('animelogon.newProject', { template: 'minimal', parent: workspace, name: 'it-new' });
  check(made && fs.existsSync(path.join(made, 'component.alc')), `New Project made ${made}`);
  await until('the new project in animelogon.componentPaths', () => api.contextPaths().component.some((p) => same(p, made!)), 30);
  step(`New Project made ${path.basename(made!)} from minimal; it is listed`);
  fs.rmSync(made!, { recursive: true, force: true });
  await until('the deleted project to go', () => !api.contextPaths().all.some((p) => same(p, made!)), 30);
  step('its folder deleted: no longer listed');

  // A parser that reads no plugins: a broken plugin.xml saved puts no problem, and the status bar says why.
  const old = process.env.ALC_IT_OLD_PARSER;
  if (old) {
    const parser = process.env.ALC_PARSER;
    process.env.ALC_PARSER = old;
    try {
      const text = doc.getText();
      const at = text.indexOf('<scene');
      const edit = new vscode.WorkspaceEdit();
      edit.insert(xml, doc.positionAt(at), '<bogus/>');
      check(await vscode.workspace.applyEdit(edit), 'the edit was not applied');
      check(await doc.save(), 'plugin.xml was not saved');
      const told = await until('the status bar to say the parser reads no plugins', () => (/reads no plugins/.test(api.statusBar()?.text ?? '') ? api.statusBar() : undefined), 60);
      await pause(3000);
      check(alcProblems(xml).length === 0, `a parser that reads no plugins put problems: ${JSON.stringify(alcProblems(xml))}`);
      step(`a parser that reads no plugins: no problem; status bar "${told.text}"`);
    } finally {
      if (parser === undefined) delete process.env.ALC_PARSER;
      else process.env.ALC_PARSER = parser;
    }
    await vscode.commands.executeCommand('undo');
    check(await doc.save(), 'plugin.xml was not saved');
    await until('the status bar to name the plugin again', () => (/reads no plugins/.test(api.statusBar()?.text ?? '') ? undefined : true), 60);
    step(`the parser back: status bar "${api.statusBar()?.text}"`);
  }
}

// The scopes the grammar gives a component with markup, blocks, directives, CSS and Lua, through the
// command VS Code's own colorization tests use. ALC_IT_SAMPLE names the component.alc; the tokens
// go to ALC_IT_TOKENS when it is set.
interface Token {
  c: string;
  t: string;
}

async function grammar(sample: string): Promise<void> {
  const tokens = await vscode.commands.executeCommand<Token[]>('_workbench.captureSyntaxTokens', vscode.Uri.file(sample));
  check(Array.isArray(tokens) && tokens.length > 0, 'no tokens captured');
  if (process.env.ALC_IT_TOKENS) fs.writeFileSync(process.env.ALC_IT_TOKENS, JSON.stringify(tokens, null, 1));
  const scoped = (text: string, scope: string) => tokens.some((t) => t.c.trim() === text && t.t.split(' ').includes(scope));
  const want: Array<[string, string]> = [
    ['meta', 'entity.name.tag.declaration.alc'],
    ['div', 'entity.name.tag.alc'],
    ['on', 'keyword.control.directive.alc'],
    ['click', 'entity.other.attribute-name.alc'],
    ['Settings', 'support.class.builtin.alc'],
    ['#each', 'keyword.control.block.alc'],
    ['/if', 'keyword.control.block.alc'],
    ['as', 'keyword.control.as.alc'],
    ['and', 'keyword.operator.logical.alc'],
    ['\\u{E73A}', 'constant.character.escape.alc'],
    ['local', 'source.lua'],
    ['function', 'meta.embedded.block.lua'],
    ['font-weight', 'support.type.property-name.css'],
    ['display', 'meta.embedded.block.css'],
  ];
  const missing = want.filter(([text, scope]) => !scoped(text, scope));
  check(missing.length === 0, `tokens without their scope: ${JSON.stringify(missing)}`);
  step(`grammar: ${want.length} scopes as expected in ${tokens.length} tokens`);
}

// Restricted Mode (ALC_IT_RESTRICTED): a saved error brings no problem and no language server runs;
// the Check command, which the person runs, checks.
async function restricted(uri: vscode.Uri, doc: vscode.TextDocument, api: Api): Promise<void> {
  check(!vscode.workspace.isTrusted, 'ALC_IT_RESTRICTED needs a workspace that is not trusted');
  await replace(doc, '<p>{Settings.words}</p>', '<p fade="1">{Settings.words}</p>');
  await pause(10000);
  const shown = [...alcProblems(uri), ...serverProblems(uri)];
  check(shown.length === 0, `problems in Restricted Mode: ${JSON.stringify(shown)}`);
  check(!api.languageServer(), 'the language server runs in Restricted Mode');
  step('Restricted Mode: a saved error brought no problem, and no language server runs');
  await vscode.commands.executeCommand('animelogon.check', uri);
  const problem = await until("the Check command's problem", () => alcProblems(uri)[0], 60);
  check(/fade/.test(problem.message), `the problem says ${problem.message}`);
  step(`Restricted Mode: the Check command checked: ${problem.message}`);
  await replace(doc, '<p fade="1">', '<p>');
}

export async function run(): Promise<void> {
  try {
    const folder = process.env.ALC_IT_COMPONENT;
    check(folder && fs.existsSync(path.join(folder, 'component.alc')), 'ALC_IT_COMPONENT names no component');
    const uri = vscode.Uri.file(path.join(folder!, 'component.alc'));
    const doc = await vscode.workspace.openTextDocument(uri);
    await vscode.window.showTextDocument(doc);
    check(doc.languageId === 'animelogon-component', `component.alc is ${doc.languageId}`);
    step(`language: ${doc.languageId}`);

    const extension = vscode.extensions.getExtension('animelogon.animelogon-components');
    check(extension, 'the extension is not there');
    await extension!.activate();
    step('activated');
    // The checks on save are checked first, without the language server.
    if (process.env.ALC_IT_LSP) await setLanguageServer(false, extension!.exports as Api);

    const lines = doc.getText().split(/\r?\n/);
    const settings = lines.findIndex((l) => l.startsWith('<settings>'));
    const folds = (await vscode.commands.executeCommand<vscode.FoldingRange[]>('vscode.executeFoldingRangeProvider', uri)) ?? [];
    check(
      folds.some((f) => f.start === settings),
      `no fold starts at <settings> (line ${settings}): ${JSON.stringify(folds)}`,
    );
    step(`folding: ${folds.map((f) => `${f.start}-${f.end}`).join(' ')}`);

    const end = new vscode.Position(doc.lineCount - 1, 0);
    const completions = await vscode.commands.executeCommand<vscode.CompletionList>('vscode.executeCompletionItemProvider', uri, end);
    const snippets = completions.items
      .filter((i) => i.kind === vscode.CompletionItemKind.Snippet)
      .map((i) => (typeof i.label === 'string' ? i.label : i.label.label));
    check(['each', 'meta', 'settings', 'service'].every((s) => snippets.includes(s)), `snippets offered: ${JSON.stringify(snippets)}`);
    step(`snippets: ${snippets.length} offered`);

    if (process.env.ALC_IT_RESTRICTED) {
      await restricted(uri, doc, extension!.exports as Api);
      result.ok = true;
      write();
      return;
    }

    // The component as it is has no problem.
    await pause(3000);
    check(alcProblems(uri).length === 0, `problems before any change: ${JSON.stringify(alcProblems(uri))}`);
    step('no problems at first');

    const line = lines.findIndex((l) => l.includes('<p>{Settings.words}</p>'));
    await replace(doc, '<p>{Settings.words}</p>', '<p fade="1">{Settings.words}</p>');
    const problem = await until('a problem from alc', () => alcProblems(uri)[0], 60);
    check(problem.range.start.line === line, `the problem is on line ${problem.range.start.line}, not ${line}`);
    check(problem.severity === vscode.DiagnosticSeverity.Error, `the problem is of severity ${problem.severity}`);
    check(/fade/.test(problem.message), `the problem says ${problem.message}`);
    step(`problem on line ${problem.range.start.line} (0-based), columns ${problem.range.start.character}-${problem.range.end.character}: ${problem.message}`);

    await replace(doc, '<p fade="1">', '<p>');
    await until('the problem to go', () => alcProblems(uri).length === 0, 60);
    step('the problem went when the error was taken away');

    // A check alc cannot make leaves the problems shown as they were.
    await replace(doc, '<p>{Settings.words}</p>', '<p fade="1">{Settings.words}</p>');
    await until('the problem again', () => alcProblems(uri)[0], 60);
    const parser = process.env.ALC_PARSER;
    process.env.ALC_PARSER = path.join(folder!, 'no-such-parser.exe');
    try {
      await replace(doc, '<p fade="1">', '<p>');
      await pause(8000);
      check(alcProblems(uri).length === 1, `without a parser the problems became ${JSON.stringify(alcProblems(uri))}`);
      step('without a parser the problem stayed');
    } finally {
      if (parser === undefined) delete process.env.ALC_PARSER;
      else process.env.ALC_PARSER = parser;
    }

    await vscode.commands.executeCommand('animelogon.check', uri);
    await until('the problem to go once alc can check again', () => alcProblems(uri).length === 0, 60);
    step('the Check command checked again');

    await vscode.commands.executeCommand('animelogon.info', uri);
    step('the Info command ran');

    if (process.env.ALC_IT_LSP) await languageServer(uri, doc, extension!.exports as Api);
    if (process.env.ALC_IT_PLUGIN) await folders(folder!, process.env.ALC_IT_PLUGIN, extension!.exports as Api);
    if (process.env.ALC_IT_COMMANDS) await commands(folder!, uri);
    if (process.env.ALC_IT_THEME) await theme(process.env.ALC_IT_THEME);
    if (process.env.ALC_IT_SAMPLE) await grammar(process.env.ALC_IT_SAMPLE);
    if (process.env.ALC_IT_SETUP) await setup(folder!, uri, doc, extension!.exports);
    const linger = Number(process.env.ALC_IT_LINGER ?? 0);
    if (linger > 0) {
      await vscode.commands.executeCommand('animelogon.projects.focus');
      if (process.env.ALC_IT_PLUGIN) await vscode.window.showTextDocument(vscode.Uri.file(path.join(process.env.ALC_IT_PLUGIN, 'plugin.xml')));
      step('lingering');
      await pause(linger * 1000);
    }
    result.ok = true;
  } catch (e) {
    result.error = e instanceof Error ? (e.stack ?? e.message) : String(e);
    write();
    throw e;
  }
  write();
}
