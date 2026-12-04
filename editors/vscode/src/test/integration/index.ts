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

    await vscode.commands.executeCommand('animelogon.doctor', uri);
    step('the Doctor command ran');

    if (process.env.ALC_IT_COMMANDS) await commands(folder!, uri);
    if (process.env.ALC_IT_THEME) await theme(process.env.ALC_IT_THEME);
    if (process.env.ALC_IT_SAMPLE) await grammar(process.env.ALC_IT_SAMPLE);
    if (process.env.ALC_IT_SETUP) await setup(folder!, uri, doc, extension!.exports);
    result.ok = true;
  } catch (e) {
    result.error = e instanceof Error ? (e.stack ?? e.message) : String(e);
    write();
    throw e;
  }
  write();
}
